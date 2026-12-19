/* Statically translated sound driver (CD Z80 files or cartridge M1), YM2610 and CD-DA.
 * The differential test build can also run the chips reference core. */
#ifdef NGL_AOT_ONLY_Z80
#define CHIPS_Z80_NO_TICK
#endif
#define CHIPS_IMPL
extern "C" {
#include "ngcd.h"
#include "savestate.h"
}
#include "z80.h"
#include "ymfm_opn.h"
#include <vector>
#include <string>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <cstdio>

#ifdef NGL_Z80_AOT_SOURCE
#include "miniz.h"
#include <unordered_map>
using Z80AotTick = uint64_t (*)(z80_t *, uint64_t);
/* opcode is the generator's instruction key: 0x000-0x0FF unprefixed, 0x100 ED, 0x200 DD,
   0x300 FD, 0x400 CB, 0x500 DD CB and 0x600 FD CB with the final opcode byte. Unprefixed and ED
   instructions occupy consecutive phases after their opcode phase. CB, DD and FD instructions
   list the phases after their prefix step explicitly and check the opcode bytes the core loads
   at the guard phases. */
using Z80NativeFn = uint64_t (*)(z80_t *, uint64_t);
struct Z80AotInstruction {
    uint16_t opcode;
    uint16_t first_cycle;
    uint8_t tick_count;
    const Z80AotTick *ticks;
    const uint16_t *steps = nullptr;
    uint16_t guard_step[2] = {};
    uint8_t guard_byte[2] = {};
    uint8_t length = 0;               /* bytes of the encoding */
    Z80NativeFn native = nullptr;     /* whole instruction as one native function */
    uint8_t native_ticks = 0;         /* longest tick path of that function */
};
/* Native instruction functions (generated, see tools/recomp_z80.py) call back into these. */
static inline uint64_t z80n_tick(z80_t *cpu, uint64_t pins);
static inline uint64_t z80n_fetch(z80_t *cpu, uint64_t pins);
static inline uint64_t z80n_last(z80_t *cpu, uint64_t pins);
static inline bool z80n_can_chain(const z80_t *cpu);
static inline uint64_t z80n_chain(z80_t *cpu, uint64_t pins, Z80NativeFn next);
static int nat_t;            /* line tick the native code is executing */
static int z80_watch = -1;   /* NGL_Z80_WATCH=hex address: log how execution got there */
static z80_t z80;            /* the sound CPU */
static uint16_t z80_previous, z80_current;   /* last two instruction addresses looked up */
static uint16_t z80_history[16][2];           /* strict mode: recent instruction addresses and SP */
static unsigned z80_history_at;
#define NGL_Z80_NATIVE 1
/* Every encoding (generated at build time from the reference core, tools/recomp_z80.py --generic). */
#include NGL_Z80_AOT_SOURCE
#include "z80_game.h"
static const Z80GameTable *z80_game;   /* static table of the running cartridge, if any */
static bool z80_game_on;               /* z80_game belongs to the loaded M1 */
static void z80_game_select(const Z80GameTable *table);
#ifdef NGL_AOT_ONLY_Z80
static constexpr bool z80_strict = true, z80_aot_active = true, z80_aot_verify = false;
#else
static bool z80_aot_active, z80_aot_verify;
static bool z80_strict;      /* NGL_Z80_STRICT=1: only statically translated code, no reference core */
#endif

static inline uint8_t *cart_z80_ptr(uint16_t a, bool wr);

/* The byte the Z80 reads at logical address a under the current mapping. */
static inline uint8_t z80_peek(uint16_t a)
{
    if (ng->sys != SYS_AES) return ng->z80ram[a];
    const uint8_t *p = cart_z80_ptr(a, false);
    return p ? *p : 0xFF;
}

#ifndef NGL_AOT_ONLY_Z80
/* Encoding key of the instruction in memory at a (see z80_game.h). */
static unsigned z80_decode_key(uint16_t a)
{
    const uint8_t op = z80_peek(a);
    unsigned key = op;
    if (op == 0xED) key = 0x100 + z80_peek((uint16_t)(a + 1));
    else if (op == 0xCB) key = 0x400 + z80_peek((uint16_t)(a + 1));
    else if (op == 0xDD || op == 0xFD) {
        const uint8_t next = z80_peek((uint16_t)(a + 1));
        key = next == 0xCB ? (op == 0xDD ? 0x500 : 0x600) + z80_peek((uint16_t)(a + 3))
                           : (op == 0xDD ? 0x200 : 0x300) + next;
    }
    return key;
}

#endif

/* Compare only the opcode bytes recorded by the translator. Immediate operands and
   the DD/FD CB displacement are live bus reads and may change independently. */
static bool z80_ram_matches(uint16_t a, const Z80GameCode &code)
{
    if (!code.length || code.key >= 0x700 || z80_peek(a) != code.bytes[0]) return false;
    if (code.key >= 0x100 && z80_peek((uint16_t)(a + 1)) != code.bytes[1]) return false;
    return code.key < 0x500 || z80_peek((uint16_t)(a + 3)) == code.bytes[3];
}

static const Z80AotInstruction *z80_static_lookup(uint16_t a)
{
    if (!z80_game_on) return nullptr;
    const Z80GameCode *code = nullptr;
    uint32_t window_end;
    if (ng->sys == SYS_CD || a >= 0xF800) {
        /* RAM: an instruction the translator found at this address with the encoding RAM holds
           now (entries sorted by address; the encodings read their operands from RAM) */
        const auto *first = z80_game->ram, *last = z80_game->ram + z80_game->ram_count;
        for (const auto *entry = std::lower_bound(first, last, a,
                                                  [](const Z80GameRam &e, uint16_t v) { return e.address < v; });
             entry != last && entry->address == a; entry++)
            if (z80_ram_matches(a, entry->code)) return z80_aot_key[entry->code.key];
        return nullptr;
    }
    if (a < 0x8000) {
        code = &z80_game->fixed[a];
        window_end = 0x8000;
    } else if (a < 0xF800) {
        const uint8_t *p = cart_z80_ptr(a, false);
        if (!p) return nullptr;
        const uint32_t physical = (uint32_t)(p - ng->m1);
        const auto *first = z80_game->banked, *last = z80_game->banked + z80_game->banked_count;
        const auto *found = std::lower_bound(first, last, physical,
                                             [](const Z80GameBanked &e, uint32_t v) { return e.physical < v; });
        if (found == last || found->physical != physical) return nullptr;
        code = &found->code;
        window_end = a < 0xC000 ? 0xC000 : a < 0xE000 ? 0xE000 : a < 0xF000 ? 0xF000 : 0xF800;
    }
    if (!code->length || code->length > 4 || code->key >= 0x700) return nullptr;
    if (a + code->length > window_end)
        for (int i = 0; i < code->length; i++)
            if (z80_peek((uint16_t)(a + i)) != code->bytes[i]) return nullptr;
    return z80_aot_key[code->key];
}

[[noreturn]] static void z80_strict_fail(const char *what, uint16_t a)
{
    const uint8_t *p = a < 0xF800 && ng->sys == SYS_AES ? cart_z80_ptr(a, false) : nullptr;
    port_log("Z80 strict: %s at %04x (M1 offset %06lx, bytes %02x %02x %02x %02x), previous %04x, "
             "banks %02x %02x %02x %02x, frame %llu line %d\n", what, a,
             p ? (unsigned long)(p - ng->m1) : 0xFFFFFFul, z80_peek(a), z80_peek((uint16_t)(a + 1)),
             z80_peek((uint16_t)(a + 2)), z80_peek((uint16_t)(a + 3)), z80_current,
             ng->z80_bank[0], ng->z80_bank[1], ng->z80_bank[2], ng->z80_bank[3],
             (unsigned long long)ng->frame, ng->vpos);
    port_log("Z80 strict: recent instructions (address/SP):");
    for (unsigned i = 0; i < 16; i++) {
        const auto &h = z80_history[(z80_history_at + i) & 15];
        port_log(" %04x/%04x", h[0], h[1]);
    }
    port_log("\nZ80 strict: stack %02x%02x %02x%02x %02x%02x\n", z80_peek((uint16_t)(z80.sp + 1)), z80_peek(z80.sp),
             z80_peek((uint16_t)(z80.sp + 3)), z80_peek((uint16_t)(z80.sp + 2)),
             z80_peek((uint16_t)(z80.sp + 5)), z80_peek((uint16_t)(z80.sp + 4)));
    std::fflush(nullptr);
    std::exit(3);
}

static const Z80AotInstruction *z80_aot_lookup(uint16_t a)
{
#ifndef NGL_AOT_ONLY_Z80
    if (!z80_strict) return z80_aot_key[z80_decode_key(a)];
#endif
    const Z80AotInstruction *instruction = z80_static_lookup(a);
    if (!instruction) z80_strict_fail(z80_game_on ? "no static translation" : "no static table for this M1", a);
    if (a != z80_current) {
        z80_previous = z80_current, z80_current = a;
        z80_history[z80_history_at++ & 15][0] = a;
        z80_history[(z80_history_at - 1) & 15][1] = z80.sp;
    }
    return instruction;
}
#endif
#ifdef NGL_Z80_NATIVE
static bool z80_native_on;   /* NGL_Z80_NATIVE=0 keeps the per-tick phases for comparison */
#endif

static const int OUT_RATE = 44100;

class YmIf : public ymfm::ymfm_interface {
public:
    int32_t timer[2] = { -1, -1 };   /* remaining YM cycles, -1 = off */
    bool irq = false;
    void ymfm_set_timer(uint32_t tnum, int32_t clocks) override { timer[tnum] = clocks; }
    void ymfm_update_irq(bool asserted) override { irq = asserted; }
    uint8_t ymfm_external_read(ymfm::access_class type, uint32_t address) override {
        if (ng->sys == SYS_AES) {     /* cartridge: V-ROMs (A and B possibly separate) */
            if (type == ymfm::ACCESS_ADPCM_A) return address < ng->vroma_size ? ng->vroma[address] : 0;
            if (type == ymfm::ACCESS_ADPCM_B) return address < ng->vromb_size ? ng->vromb[address] : 0;
            return 0;
        }
        /* CD: ADPCM-A reads the PCM RAM; ADPCM-B has no memory and reads $08 (MiSTer core, neogeo.sv:
           "CD has no ADPCM-B") */
        if (type == ymfm::ACCESS_ADPCM_A) return ng->pcm[address & 0xFFFFF];
        if (type == ymfm::ACCESS_ADPCM_B) return 0x08;
        return 0;
    }
    void expire(uint32_t t) { m_engine->engine_timer_expired(t); }
};

static YmIf ymif;
static FILE *ymlog_wr, *ymlog_out;     /* NGL_YMLOG, see ymlog_open */
static uint64_t ym_clocks;
static void ymlog_open(void);
static ymfm::ym2610 *ym;
static uint64_t pins;
static constexpr uint16_t Z80_AOT_IM0_ORIGIN = 0xFFFE;
#ifdef NGL_Z80_AOT_SOURCE
static constexpr uint16_t Z80_AOT_NO_ORIGIN = 0xFFFF;
static constexpr uint8_t Z80_AOT_PC_CHANGED = 0xFF;
static uint16_t z80_aot_origin = Z80_AOT_NO_ORIGIN;
static uint64_t z80_aot_ticks, z80_aot_bodies, z80_aot_interrupts, z80_reference_ticks;

template<uint16_t Next>
static uint64_t z80_aot_fetch_opcode(z80_t *cpu, uint64_t pins)
{
    if (pins & Z80_WAIT) return pins;
    cpu->opcode = _z80_get_db(pins);
    cpu->step = Next;
    return pins;
}

template<uint16_t Next>
static uint64_t z80_aot_refresh(z80_t *cpu, uint64_t pins)
{
    cpu->step = Next;
    return _z80_refresh(cpu, pins);
}

static uint64_t z80_aot_finish_ed_fetch(z80_t *cpu, uint64_t pins)
{
    cpu->step = 256 + cpu->opcode;
    return pins;
}

static uint64_t z80_aot_im0_begin(z80_t *cpu, uint64_t pins)
{
    cpu->iff1 = cpu->iff2 = false;
    cpu->step = Z80_INT_IM0_STEP + 1;
    return pins;
}

static uint64_t z80_aot_im0_acknowledge(z80_t *cpu, uint64_t pins)
{
    cpu->step = Z80_INT_IM0_STEP + 2;
    return pins | Z80_M1 | Z80_IORQ;
}

static uint64_t z80_aot_im0_rst38(z80_t *cpu, uint64_t pins)
{
    cpu->addr = cpu->hl;
    cpu->step = 0xFF;
    return pins;
}

/* z80_reset and z80_init leave the core in the overlapped NOP phase at PC 0 (z80_prefetch), which
   starts the first opcode fetch. It belongs to the CPU reset sequence, not to a ROM instruction. */
static uint64_t z80_aot_reset_fetch(z80_t *cpu, uint64_t pins)
{
    return _z80_fetch(cpu, pins);
}

static Z80AotTick z80_aot_body_tick(const Z80AotInstruction &instruction, uint16_t step)
{
    if (instruction.steps) {
        for (unsigned i = 0; i < instruction.tick_count; i++)
            if (instruction.steps[i] == step) return instruction.ticks[i];
        return nullptr;
    }
    if (step == instruction.opcode) return instruction.ticks[0];
    if (step < instruction.first_cycle) return nullptr;
    const unsigned tick = step - instruction.first_cycle + 1;
    return tick < instruction.tick_count ? instruction.ticks[tick] : nullptr;
}

static uint64_t z80_aot_finish_fetch(z80_t *cpu, uint64_t pins)
{
    cpu->addr = cpu->hl;
    cpu->step = cpu->opcode;
    return pins;
}

static uint8_t z80_aot_pc_delta(uint16_t step)
{
    const unsigned cycle = (unsigned)step - z80_aot_first_cycle;
    return cycle < sizeof z80_aot_pc_deltas ? z80_aot_pc_deltas[cycle] : 0;
}

/* CB, DD and FD phases after the prefix step. Their instruction is identified by the saved origin:
   DD and FD reuse the unprefixed phase numbers and their PC advance depends on the displacement. */
static bool z80_aot_prefixed_phase()
{
    return z80.prefix_active && (z80.hlx_idx != 0 || (z80.step >= Z80_CB_M1_T2 && z80.step <= Z80_CB_M1_T4) ||
                                 (z80.step >= Z80_CB_STEP && z80.step < Z80_DDFDCB_STEP));
}

static uint8_t z80_aot_first_byte(uint16_t key)
{
    static constexpr uint8_t prefixes[] = { 0, 0xED, 0xDD, 0xFD, 0xCB, 0xDD, 0xFD };
    return key < 0x100 ? (uint8_t)key : prefixes[key >> 8];
}

static Z80AotTick z80_aot_prefix_tick(uint16_t key)
{
    switch (z80_aot_first_byte(key)) {
    case 0xED: return _z80_fetch_ed;
    case 0xDD: return _z80_fetch_dd;
    case 0xFD: return _z80_fetch_fd;
    case 0xCB: return _z80_fetch_cb;
    }
    return nullptr;
}

static Z80AotTick compiled_prefixed_tick(uint64_t input, uint16_t &origin)
{
    const uint16_t pc = z80_aot_origin;
    if (pc >= Z80_AOT_IM0_ORIGIN) return nullptr;
    const auto *instruction = z80_aot_lookup(pc);
    if (!instruction || !instruction->steps) return nullptr;
    const uint16_t step = z80.step;
    for (int i = 0; i < 2; i++)
        if (instruction->guard_step[i] == step &&
            (step == Z80_DDFDCB_STEP + 4 || !(input & Z80_WAIT)) &&
            _z80_get_db(input) != instruction->guard_byte[i])
            return nullptr;
    const auto execute = z80_aot_body_tick(*instruction, step);
    if (execute) origin = pc;
    return execute;
}

static bool z80_aot_needs_origin()
{
    if (z80_aot_prefixed_phase()) return true;
    const uint8_t delta = z80_aot_pc_delta(z80.step);
    /* IM 0 can supply RST $38 via the interrupt acknowledge bus cycle. That
       execution never fetched its opcode from a cartridge address. */
    return delta == Z80_AOT_PC_CHANGED ||
           (z80.opcode == 0xFF && (z80.step == 0xFF || delta != 0));
}

static Z80AotTick compiled_z80_tick(uint64_t input, uint16_t &origin)
{
    if (!z80_aot_active) return nullptr;
    const uint16_t step = z80.step;
    if (step >= Z80_INT_IM0_STEP && step < Z80_INT_IM0_STEP + 5) {
        static constexpr Z80AotTick ticks[] = {
            z80_aot_im0_begin, z80_aot_im0_acknowledge,
            z80_aot_fetch_opcode<Z80_INT_IM0_STEP + 3>, z80_aot_refresh<Z80_INT_IM0_STEP + 4>,
            z80_aot_im0_rst38,
        };
        if (step == Z80_INT_IM0_STEP + 4) {
            if (z80.opcode != 0xFF) return nullptr;
            origin = Z80_AOT_IM0_ORIGIN;
        }
        return ticks[step - Z80_INT_IM0_STEP];
    }
    const unsigned interrupt_tick = (unsigned)step - z80_aot_first_interrupt;
    if (interrupt_tick < sizeof z80_aot_interrupt_ticks / sizeof z80_aot_interrupt_ticks[0])
        return z80_aot_interrupt_ticks[interrupt_tick];
    if (z80_aot_origin == Z80_AOT_IM0_ORIGIN && z80.opcode == 0xFF && !z80.prefix_active) {
        const auto execute = z80_aot_body_tick(z80_op_0ff, step);
        if (execute) { origin = Z80_AOT_IM0_ORIGIN; return execute; }
    }
    if (z80_aot_prefixed_phase()) return compiled_prefixed_tick(input, origin);
    if (step == 0 && z80.pc == 0 && !z80.prefix_active) return z80_aot_reset_fetch;
    const bool opcode_step = step < 512;
    const bool base_fetch = step >= Z80_M1_T2 && step <= Z80_M1_T4;
    const bool ed_fetch = step >= Z80_ED_M1_T2 && step <= Z80_ED_M1_T4;
    const bool fetch_step = base_fetch || ed_fetch;
    const bool ed_phase = z80.prefix_active && !base_fetch && step >= 256;
    if (z80.prefix_active && !ed_phase) return nullptr;
    uint8_t pc_delta = ed_phase ? 2 : 1;
    if (!opcode_step && !fetch_step) {
        pc_delta = z80_aot_pc_delta(step);
        if (!pc_delta) return nullptr;
    }

    const uint16_t pc = pc_delta == Z80_AOT_PC_CHANGED ? z80_aot_origin : (uint16_t)(z80.pc - pc_delta);
    if (pc >= Z80_AOT_IM0_ORIGIN) return nullptr;
    const auto *instruction = z80_aot_lookup(pc);
    const uint8_t opcode = (step == Z80_M1_T2 || step == Z80_ED_M1_T2) ? _z80_get_db(input) : z80.opcode;
    if (!instruction) return nullptr;
    const bool prefixed = !ed_phase && instruction->opcode >= 256;
    const unsigned expected = prefixed ? z80_aot_first_byte(instruction->opcode) : instruction->opcode;
    if (expected != (ed_phase ? 256u + opcode : opcode)) return nullptr;
    if (!fetch_step && opcode == 0xFF && z80_aot_origin != pc) return nullptr;

    origin = pc;
    if (base_fetch) {
        static constexpr Z80AotTick ticks[] = {
            z80_aot_fetch_opcode<Z80_M1_T3>, z80_aot_refresh<Z80_M1_T4>, z80_aot_finish_fetch,
        };
        return ticks[step - Z80_M1_T2];
    }
    if (ed_fetch) {
        static constexpr Z80AotTick ticks[] = {
            z80_aot_fetch_opcode<Z80_ED_M1_T3>, z80_aot_refresh<Z80_ED_M1_T4>, z80_aot_finish_ed_fetch,
        };
        return ticks[step - Z80_ED_M1_T2];
    }
    if (prefixed) return step == expected ? z80_aot_prefix_tick(instruction->opcode) : nullptr;
    return z80_aot_body_tick(*instruction, step);
}

/* Optional pilot profile (NGL_Z80_AOT_PROFILE=<file>): attributes every tick to the instruction or
   interrupt entry it belongs to, keyed by region, location and opcode bytes, and counts how many of
   those ticks ran on the reference core. Diagnostic only; it does not change execution. */
enum : uint8_t { Z80_PROF_FIXED, Z80_PROF_BANKED, Z80_PROF_RAM, Z80_PROF_INTERRUPT };
struct Z80ProfileCounts { uint64_t starts, reference, aot; };
static const char *z80_profile_path;
static std::unordered_map<uint64_t, Z80ProfileCounts> z80_profile;
static uint64_t z80_profile_key = ~0ull;
static uint8_t z80_profile_bytes;
static uint64_t z80_profile_reference, z80_profile_aot;

static void z80_profile_flush()
{
    if (z80_profile_key != ~0ull) {
        auto &counts = z80_profile[z80_profile_key];
        counts.starts++;
        counts.reference += z80_profile_reference;
        counts.aot += z80_profile_aot;
    }
    z80_profile_reference = z80_profile_aot = 0;
}

static uint64_t z80_profile_location(uint16_t a)
{
    if (ng->sys != SYS_AES || a >= 0xF800) return (uint64_t)Z80_PROF_RAM << 56 | a;
    if (a < 0x8000) return (uint64_t)Z80_PROF_FIXED << 56 | a;
    uint32_t o;
    if (a < 0xC000) o = (uint32_t)ng->z80_bank[3] * 0x4000 + (a & 0x3FFF);
    else if (a < 0xE000) o = (uint32_t)ng->z80_bank[2] * 0x2000 + (a & 0x1FFF);
    else if (a < 0xF000) o = (uint32_t)ng->z80_bank[1] * 0x1000 + (a & 0x0FFF);
    else o = (uint32_t)ng->z80_bank[0] * 0x0800 + (a & 0x07FF);
    if (ng->m1_size) o %= ng->m1_size;
    return (uint64_t)Z80_PROF_BANKED << 56 | (uint64_t)a << 24 | (o & 0xFFFFFF);
}

static void z80_profile_tick(uint64_t input, bool reference)
{
    const uint16_t step = z80.step;
    if (step == Z80_M1_T2) {
        z80_profile_flush();
        z80_profile_key = z80_profile_location(Z80_GET_ADDR(input));
        z80_profile_bytes = 0;
    } else if (step == Z80_NMI_STEP || step == Z80_INT_IM0_STEP || step == Z80_INT_IM1_STEP ||
               step == Z80_INT_IM2_STEP) {
        z80_profile_flush();
        z80_profile_key = (uint64_t)Z80_PROF_INTERRUPT << 56 | step;
        z80_profile_bytes = 2;
    }
    const bool fetch = step == Z80_M1_T2 || step == Z80_CB_M1_T2 || step == Z80_ED_M1_T2 ||
                       step == Z80_DDFD_M1_T2;
    if (fetch && !(input & Z80_WAIT) && z80_profile_bytes < 2 && z80_profile_key != ~0ull) {
        z80_profile_key |= (uint64_t)_z80_get_db(input) << (40 + 8 * z80_profile_bytes);
        z80_profile_key |= 1ull << (58 + z80_profile_bytes);
        z80_profile_bytes++;
    }
    if (reference) z80_profile_reference++; else z80_profile_aot++;
}

static void z80_profile_write()
{
    if (!z80_profile_path) return;
    z80_profile_flush();
    FILE *f = std::fopen(z80_profile_path, "w");
    if (!f) return;
    std::fprintf(f, "# region address physical bytes starts reference aot\n");
    for (const auto &[key, counts] : z80_profile) {
        const unsigned region = (unsigned)(key >> 56) & 3, count = (unsigned)(key >> 58) & 3;
        const unsigned b0 = (unsigned)(key >> 40) & 0xFF, b1 = (unsigned)(key >> 48) & 0xFF;
        unsigned address = (unsigned)(key & 0xFFFF), physical = address;
        if (region == Z80_PROF_BANKED) { address = (unsigned)(key >> 24) & 0xFFFF; physical = (unsigned)key & 0xFFFFFF; }
        static const char *names[] = { "fixed", "banked", "ram", "interrupt" };
        std::fprintf(f, "%s %04x %06x ", names[region], address, physical);
        if (region == Z80_PROF_INTERRUPT) std::fprintf(f, "step%u", address);
        else if (count == 0) std::fprintf(f, "-");
        else if (count == 1) std::fprintf(f, "%02x", b0);
        else std::fprintf(f, "%02x%02x", b0, b1);
        std::fprintf(f, " %llu %llu %llu\n", (unsigned long long)counts.starts,
                     (unsigned long long)counts.reference, (unsigned long long)counts.aot);
    }
    std::fclose(f);
}

static uint64_t step_z80(uint64_t input)
{
    uint16_t origin = Z80_AOT_NO_ORIGIN;
    const auto execute = compiled_z80_tick(input, origin);
    if (z80_profile_path) z80_profile_tick(input, !execute);
    if (!execute) {
        if (z80_strict) z80_strict_fail("reference core needed", (uint16_t)(z80.pc - 1));
#ifndef NGL_AOT_ONLY_Z80
        z80_aot_origin = Z80_AOT_NO_ORIGIN;
        z80_reference_ticks++;
        return z80_tick(&z80, input);
#endif
    }
#ifndef NGL_AOT_ONLY_Z80
    z80_t reference;
    if (z80_aot_verify) std::memcpy(&reference, &z80, sizeof reference);
#endif
    if (z80.prefix_active ? z80.hlx_idx == 0 && z80.step >= 256 && z80.step < 512
                          : z80.step < 256 && z80.step != 0xED)
        z80_aot_bodies++;   /* once per instruction: at its opcode step, or its CB, DD or FD prefix step */
    if (z80.step == Z80_NMI_STEP || z80.step == Z80_INT_IM0_STEP ||
        z80.step == Z80_INT_IM1_STEP || z80.step == Z80_INT_IM2_STEP)
        z80_aot_interrupts++;
    uint64_t next = execute(&z80, input & ~(Z80_CTRL_PIN_MASK | Z80_RETI));
    const uint64_t rising_nmi = (next ^ z80.pins) & next;
    z80.pins = next;
    z80.int_bits = ((z80.int_bits | rising_nmi) & Z80_NMI) | (next & Z80_INT);
#ifndef NGL_AOT_ONLY_Z80
    if (z80_aot_verify) {
        const uint16_t pc = reference.pc, step = reference.step;
        uint64_t expected = z80_tick(&reference, input);
        if (expected != next || std::memcmp(&z80, &reference, sizeof z80) != 0) {
            port_log("Z80 AOT mismatch: PC=%04x phase=%u (frame %llu line %d)\n", pc, step,
                     (unsigned long long)ng->frame, ng->vpos);
            std::exit(2);
        }
    }
#endif
    z80_aot_ticks++;
    z80_aot_origin = origin;
    return next;
}
#endif
static bool nmi_pending;   /* a sound command is latched and not yet read (port $00) */
static bool nmi_enabled;   /* NEO-ZMC/Z80 NMI gate: OUT $08 enables, OUT $18 disables, off after reset (MAME
                              audio_cpu_enable_nmi_w, neogeodev wiki Z80 port map); a command that arrives while it
                              is off stays pending and raises the NMI once the driver enables it */
unsigned long snd_stat_cmd, snd_stat_ymw, snd_stat_nmi_ack;

static uint32_t ym_rate;
static int ym_div = 144;            /* YM cycles per sample */
#ifdef NGL_GLES3
static int ym_acc;                 /* YM clocks since the last sample (whole numbers) */
#else
static double ym_acc;                 /* YM clocks since the last sample (whole numbers) */
#endif
static std::vector<int32_t> ym_buf;   /* stereo pairs (L,R) of this frame */
static std::vector<int16_t> out_ring; /* finished 44.1 kHz samples */
static size_t ring_r, ring_w;
static int16_t cd_buf[588 * 2 * 8];
static int cd_avail, cd_idx;
static double out_acc;                /* fraction of 44.1 kHz output samples */

extern "C" int sound_output_rate(void) { return OUT_RATE; }

/* Band-limited resampling of the YM2610 output to 44.1 kHz. The board outputs an analog signal, so content
   above 22.05 kHz must not fold back into the audible band as it does when picking the nearest sample.
   ymfm runs at its maximum fidelity, clock/16 (503 kHz): FM and ADPCM are held for 9 samples (the 55.9 kHz
   rate of the chip's DAC), the SSG is resolved fully. Two steps:
   1. decimation by 9 to 55.9 kHz (d1_*): Blackman windowed sinc, 241 taps, cutoff 27 kHz: flat to 20 kHz,
      at least 79 dB down from 33.8 kHz (what would fold below 22.05 kHz), at least 75 dB above that;
   2. 55.9 kHz to 44.1 kHz (rs_*): Blackman windowed sinc, 64 taps, cutoff 19.8 kHz: flat to 18 kHz, at least
      64 dB down above 22.05 kHz; 256 phases, the delay is RS_HALF input samples. The coefficients are integers computed with basic
   arithmetic only (no libm), so Linux and Windows give identical samples. The board's analog output stage is
   not modelled: no schematic values for it are documented.
   The read position runs on across frames with a fixed step (input samples per output sample, 32.32 fixed
   point), so the sampling instants do not depend on how the samples are split into frames. RS_SLACK samples of
   room on both sides absorb the small difference between the samples made and read in one frame. */
static constexpr int RS_HALF = 32, RS_TAPS = 2 * RS_HALF, RS_PHASES = 256, RS_SLACK = 16;
static constexpr int RS_HIST = 2 * RS_HALF + 2 * RS_SLACK;
static constexpr int64_t RS_ONE = (int64_t)1 << 32;
static constexpr int64_t RS_POS0 = (int64_t)(RS_HIST - RS_HALF - RS_SLACK) << 32;   /* nominal frame start */
static constexpr double RS_CUTOFF_HZ = 19800.0;
static int32_t rs_kernel[RS_PHASES + 1][RS_TAPS];
static int32_t rs_hist[RS_HIST * 2];      /* the last RS_HIST input samples (L,R) */
static int64_t rs_pos = RS_POS0;          /* read position at the next output sample, 0 = first history sample */
static int64_t rs_step;                   /* input samples per output sample */

/* Live playback only (sound_set_output_ratio): the window's frame rate differs from the game's (60 Hz mode) and
   the queue is steered against clock drift, so the output gets ratio x the nominal samples per frame. The YM
   read step is divided by the ratio; CD-DA (44.1 kHz) gets its own resampler, so both stay at the game's speed
   in one band-limited step. Headless runs never set a ratio and stay bit-exact. */
static bool rs_live;
static double rs_ratio = 1.0, out_acc_live;
static int32_t cd_kernel[RS_PHASES + 1][RS_TAPS];
static int32_t cd_hist[RS_HIST * 2];
static int64_t cd_pos = RS_POS0;

/* step 1: decimation by 9 of the 503 kHz chip output (coefficients Q18) */
#ifdef NGL_GLES3
static constexpr int D1_FACTOR = 1, D1_TAPS = 1, D1_RING = 4;
#else
static constexpr int D1_FACTOR = 9, D1_TAPS = 241, D1_RING = 256;
#endif
static constexpr double D1_CUTOFF_HZ = 27000.0;
static int32_t d1_kernel[D1_TAPS];
static int32_t d1_ring[D1_RING * 2];      /* the last chip samples (L,R) */
static uint32_t d1_w;                     /* samples written so far (ring index = d1_w % D1_RING) */
static int d1_phase;                      /* chip samples since the last decimated one */

static void rs_reset(void)
{
    std::memset(d1_ring, 0, sizeof d1_ring); d1_w = 0; d1_phase = 0;
    std::memset(rs_hist, 0, sizeof rs_hist); rs_pos = RS_POS0;
    std::memset(cd_hist, 0, sizeof cd_hist); cd_pos = RS_POS0; out_acc_live = 0;
}

/* One output sample from history + this frame's input (in(c, ch), c < RS_HIST: history), position pos. */
template <class In>
static inline void rs_sample(const int32_t (*kernel)[RS_TAPS], int64_t pos, size_t in_n, In in, int32_t *l, int32_t *r)
{
    int64_t k = pos >> 32;
    int phase = (int)(((pos & (RS_ONE - 1)) * RS_PHASES + RS_ONE / 2) >> 32);
    /* stay inside the samples at hand (only if the rates drift apart, see RS_SLACK) */
    if (k < RS_HALF - 1) k = RS_HALF - 1;
    if (k > (int64_t)(RS_HIST + in_n) - RS_HALF - 1) k = (int64_t)(RS_HIST + in_n) - RS_HALF - 1;
    const int32_t *h = kernel[phase];
    int64_t al = 0, ar = 0;
    size_t c0 = (size_t)(k - RS_HALF + 1);
    for (int j = 0; j < RS_TAPS; j++) { al += (int64_t)h[j] * in(c0 + j, 0); ar += (int64_t)h[j] * in(c0 + j, 1); }
    *l = (int32_t)((al + 16384) >> 15); *r = (int32_t)((ar + 16384) >> 15);
}

/* After a frame: keep the last RS_HIST input samples and move the position by the samples consumed. */
template <class In>
static void rs_advance(int32_t *hist, int64_t *pos, size_t in_n, In in)
{
    int32_t h[RS_HIST * 2];
    size_t total = RS_HIST + in_n;
    for (size_t c = total - RS_HIST, j = 0; c < total; c++, j++) { h[j * 2] = in(c, 0); h[j * 2 + 1] = in(c, 1); }
    std::memcpy(hist, h, sizeof h);
    *pos -= (int64_t)in_n << 32;
    /* back to the nominal position if the two rates ever drift apart by more than the slack */
    if (*pos < RS_POS0 - ((int64_t)RS_SLACK << 32) / 2 || *pos > RS_POS0 + ((int64_t)RS_SLACK << 32) / 2) *pos = RS_POS0;
}

extern "C" void sound_set_output_ratio(double ratio) { rs_live = true; rs_ratio = ratio; }

static double rs_sin(double x)            /* Taylor series after reduction to [-pi, pi]: deterministic */
{
    const double pi = 3.14159265358979323846;
    while (x > pi) x -= 2 * pi;
    while (x < -pi) x += 2 * pi;
    double term = x, sum = x;
    for (int n = 1; n < 30; n++) { term *= -x * x / ((2 * n) * (2 * n + 1)); sum += term; }
    return sum;
}

static void d1_init(double in_rate)
{
#ifdef NGL_GLES3
    (void)in_rate;
    return;
#endif
    const double pi = 3.14159265358979323846, fc = D1_CUTOFF_HZ / in_rate;
    double h[D1_TAPS], sum = 0;
    for (int j = 0; j < D1_TAPS; j++) {
        double t = j - (D1_TAPS - 1) / 2.0;
        double sinc = t == 0 ? 2 * fc : rs_sin(2 * pi * fc * t) / (pi * t);
        double w = 0.42 - 0.5 * rs_sin(2 * pi * j / (D1_TAPS - 1) + pi / 2) + 0.08 * rs_sin(4 * pi * j / (D1_TAPS - 1) + pi / 2);
        h[j] = sinc * w;
        sum += h[j];
    }
    int32_t total = 0;
    for (int j = 0; j < D1_TAPS; j++) {
        double v = h[j] / sum * 262144.0;
        d1_kernel[j] = (int32_t)(v < 0 ? v - 0.5 : v + 0.5);
        total += d1_kernel[j];
    }
    d1_kernel[(D1_TAPS - 1) / 2] += 262144 - total;      /* unity gain */
}

/* one chip sample into step 1; every D1_FACTOR-th sample gives a 55.9 kHz sample for step 2 */
static inline void d1_push(int32_t l, int32_t r)
{
#ifdef NGL_GLES3
    ym_buf.push_back(l);
    ym_buf.push_back(r);
    return;
#endif
    uint32_t i = d1_w++ % D1_RING;
    d1_ring[i * 2] = l; d1_ring[i * 2 + 1] = r;
    if (++d1_phase < D1_FACTOR) return;
    d1_phase = 0;
    int64_t al = 0, ar = 0;
    for (int j = 0; j < D1_TAPS; j++) {
        uint32_t k = (d1_w - 1 - (uint32_t)j) % D1_RING;
        al += (int64_t)d1_kernel[j] * d1_ring[k * 2]; ar += (int64_t)d1_kernel[j] * d1_ring[k * 2 + 1];
    }
    ym_buf.push_back((int32_t)((al + (1 << 17)) >> 18));
    ym_buf.push_back((int32_t)((ar + (1 << 17)) >> 18));
}

static void rs_init(int32_t (*kernel)[RS_TAPS], double in_rate)
{
    const double pi = 3.14159265358979323846, fc = RS_CUTOFF_HZ / in_rate;
    for (int p = 0; p <= RS_PHASES; p++) {
        double h[RS_TAPS], sum = 0;
        double frac = (double)p / RS_PHASES;
        for (int j = 0; j < RS_TAPS; j++) {
            double t = (j - RS_HALF + 1) - frac;           /* input sample position relative to the output */
            double a = 2 * pi * fc * t;
            double sinc = t == 0 ? 2 * fc : rs_sin(a) / (pi * t);
            double w = (t <= -RS_HALF || t >= RS_HALF) ? 0
                     : 0.42 + 0.5 * rs_sin(pi * t / RS_HALF + pi / 2) + 0.08 * rs_sin(2 * pi * t / RS_HALF + pi / 2);
            h[j] = sinc * w;
            sum += h[j];
        }
        int32_t total = 0, peak = 0;
        for (int j = 0; j < RS_TAPS; j++) {
            double v = h[j] / sum * 32768.0;
            kernel[p][j] = (int32_t)(v < 0 ? v - 0.5 : v + 0.5);
            total += kernel[p][j];
            if (kernel[p][j] > kernel[p][peak]) peak = j;
        }
        kernel[p][peak] += 32768 - total;              /* unity gain for every phase */
    }
}

extern "C" void sound_init(void)
{
    ym = new ymfm::ym2610(ymif);
#ifdef NGL_GLES3
    ym->set_fidelity(ymfm::OPN_FIDELITY_MIN);
#endif
    ym->reset();
    ym_rate = ym->sample_rate((uint32_t)YM_CLOCK);
    /* cycles per sample as an integer (ymfm at maximum fidelity: 16, 32 samples per raster line of 512 YM
       cycles): samples per line are thus exact and independent of the master clock, as on the hardware */
    ym_div = (int)(YM_CLOCK / ym_rate + 0.5);
    out_ring.assign(OUT_RATE, 0);
    const double chip_rate = (double)YM_CLOCK / ym_div, mid_rate = chip_rate / D1_FACTOR;
    d1_init(chip_rate);
    rs_init(rs_kernel, mid_rate);
    rs_init(cd_kernel, (double)OUT_RATE);
    rs_step = (int64_t)(mid_rate / OUT_RATE * (double)RS_ONE + 0.5);
    rs_reset();
    pins = z80_init(&z80);
#ifdef NGL_Z80_AOT_SOURCE
#ifndef NGL_AOT_ONLY_Z80
    z80_aot_active = (ng->sys == SYS_AES || ng->sys == SYS_CD) &&
                     !(std::getenv("NGL_Z80_AOT") && !std::strcmp(std::getenv("NGL_Z80_AOT"), "0"));
    z80_strict = std::getenv("NGL_Z80_STRICT") && std::strcmp(std::getenv("NGL_Z80_STRICT"), "0") != 0;
    z80_aot_verify = std::getenv("NGL_Z80_AOT_VERIFY") != nullptr;
#endif
    z80_game_select(z80_game_table());
    z80_profile_path = std::getenv("NGL_Z80_AOT_PROFILE");
    if (const char *watch = std::getenv("NGL_Z80_WATCH")) z80_watch = (int)std::strtol(watch, nullptr, 16);
#ifdef NGL_Z80_NATIVE
    {
        const char *native = std::getenv("NGL_Z80_NATIVE");
        z80_native_on = !native || std::strcmp(native, "0") != 0;
    }
#endif
#endif
}

/* A static table applies only to the M1 it was made from (format, size and CRC). */
static void z80_game_select(const Z80GameTable *table)
{
    z80_game = table;
    /* a cartridge table belongs to one M1 ROM; a CD table (size 0) to the disc of its library */
    z80_game_on = z80_aot_active && table && table->format == Z80_GAME_FORMAT &&
                  (ng->sys == SYS_CD ? table->size == 0 :
                   ng->m1 && ng->m1_size == table->size && mz_crc32(MZ_CRC32_INIT, ng->m1, ng->m1_size) == table->crc);
    if (table && !z80_game_on)
        port_log("Z80: static table does not match this M1 (format %u, size %u)\n", (unsigned)table->format,
                 (unsigned)table->size);
}

extern "C" void sound_set_z80_game(const Z80GameTable *table)
{
#ifdef NGL_Z80_AOT_SOURCE
    z80_game_select(table);
#else
    (void)table;
#endif
}

extern "C" void sound_reset_z80(void)
{
    ng->z80_bank[0] = 0x1E; ng->z80_bank[1] = 0x0E; ng->z80_bank[2] = 0x06; ng->z80_bank[3] = 0x02;   /* linear initial mapping */
    pins = z80_reset(&z80);
#ifdef NGL_Z80_AOT_SOURCE
    z80_aot_origin = Z80_AOT_NO_ORIGIN;
#endif
    nmi_pending = false;
    nmi_enabled = false;
    ng->sound_reply = 0;
}

/* 68000 writes of the current line, delivered at their Z80 cycle (68000 cycle / 3) while the Z80 runs the line
   afterwards: two commands written a few hundred cycles apart keep that distance (Windjammers sends a prefix
   and the effect 858 68000 cycles later and its NMI handler must have finished the first one). */
static struct { int at; uint8_t cmd; } cmdq[16];
static int ncmdq;

extern "C" void sound_write_cmd_at(uint8_t cmd, int pos68k)
{
    if (ng->trace) port_log("snd cmd %02x (frame %llu line %d cycle %d)\n", cmd, (unsigned long long)ng->frame, ng->vpos, pos68k);
    snd_stat_cmd++;
    if (ncmdq == 16) { ng->sound_cmd = cmdq[0].cmd; nmi_pending = true; memmove(cmdq, cmdq + 1, sizeof cmdq[0] * 15); ncmdq--; }
    int at = pos68k / 3;
    cmdq[ncmdq].at = at < 0 ? 0 : at > Z80_CYC_PER_LINE - 1 ? Z80_CYC_PER_LINE - 1 : at;
    cmdq[ncmdq].cmd = cmd;
    ncmdq++;
}

/* BIOS HLE (no cycle position): at once */
extern "C" void sound_write_cmd(uint8_t cmd)
{
    ng->sound_cmd = cmd;
    snd_stat_cmd++;
    if (ng->trace) port_log("snd cmd %02x (frame %llu line %d)\n", cmd, (unsigned long long)ng->frame, ng->vpos);
    nmi_pending = true;
}

/* Cartridge Z80: $0000-$7FFF M1 fixed, $8000-$BFFF/$C000-$DFFF/$E000-$EFFF/$F000-$F7FF banks (16/8/4/2 KiB),
   $F800-$FFFF RAM 2 KiB. Bank select: IN from port $08-$0B, upper address byte = bank. */
static inline uint8_t *cart_z80_ptr(uint16_t a, bool wr)
{
    if (a >= 0xF800) return &ng->z80ram[a];
    if (wr) return NULL;
    uint32_t o;
    if (a < 0x8000) o = a;
    else if (a < 0xC000) o = (uint32_t)ng->z80_bank[3] * 0x4000 + (a & 0x3FFF);
    else if (a < 0xE000) o = (uint32_t)ng->z80_bank[2] * 0x2000 + (a & 0x1FFF);
    else if (a < 0xF000) o = (uint32_t)ng->z80_bank[1] * 0x1000 + (a & 0x0FFF);
    else o = (uint32_t)ng->z80_bank[0] * 0x0800 + (a & 0x07FF);
    return ng->m1_size ? &ng->m1[o % ng->m1_size] : NULL;
}

static uint8_t io_read(uint8_t port, uint16_t addr)
{
    if (ng->sys == SYS_AES && port >= 0x08 && port <= 0x0B) {
        ng->z80_bank[port - 0x08] = (uint8_t)(addr >> 8);
        return 0;
    }
    switch (port) {
    case 0x00: nmi_pending = false; snd_stat_nmi_ack++; return ng->sound_cmd;
    case 0x04: return ym->read(0);
    case 0x05: return ym->read(1);
    case 0x06: return ym->read(2);
    case 0x07: return ym->read(3);
    }
    return 0;
}

static void io_write(uint8_t port, uint8_t v)
{
    switch (port) {
    case 0x04: case 0x05: case 0x06: case 0x07: {
        static bool ymlog_tried;
        if (!ymlog_tried) { ymlog_tried = true; ymlog_open(); }   /* at the first write: the ROMs are loaded */
        if (ymlog_wr) std::fprintf(ymlog_wr, "%llu %d %02x\n", (unsigned long long)ym_clocks, port & 3, v);
        ym->write(port & 3, v); snd_stat_ymw++; break;
    }
    case 0x0C: ng->sound_reply = v; break;
    case 0x00: ng->sound_cmd = 0; break;   /* clears the command latch */
    }
    if ((port & 0x1C) == 0x08) nmi_enabled = true;
    else if ((port & 0x1C) == 0x18) nmi_enabled = false;
}

/* YM2610 timers A/B: they count without a pause, a reload starts from the overflow. Stepped with the Z80 (every
   Z80 cycle = 2 YM clocks), so the timer interrupt reaches the Z80 at the right cycle and the period is not
   rounded up to the stepping (stepping once per line made every period a multiple of 512 YM clocks: music too
   slow). */
static inline void ym_timers(int clocks)
{
    for (int t = 0; t < 2; t++) {
        if (ymif.timer[t] < 0) continue;
        ymif.timer[t] -= clocks;
        if (ymif.timer[t] <= 0) {
            int32_t over = ymif.timer[t];
            ymif.timer[t] = -1;
            ymif.expire((uint32_t)t);   /* the engine may reload the timer */
            if (ymif.timer[t] > 0) ymif.timer[t] += over;
        }
    }
}

/* diagnostics: NGL_YMLOG=prefix records every YM2610 write with its YM clock (prefix.wr: "clock port value"),
   the chip's outputs per sample (prefix.out: int32 FM+ADPCM left, right, SSG) and the ADPCM data (prefix.va,
   prefix.vb), for a comparison with the jt10 of the MiSTer core (tools/jt10_sim) */
static void ymlog_open(void)
{
    const char *e = std::getenv("NGL_YMLOG");
    if (!e) return;
    std::string p = e;
    ymlog_wr = std::fopen((p + ".wr").c_str(), "w");
    ymlog_out = std::fopen((p + ".out").c_str(), "wb");
    auto dump = [&](const char *ext, const uint8_t *d, size_t n) {
        if (FILE *f = std::fopen((p + ext).c_str(), "wb")) { std::fwrite(d, 1, n, f); std::fclose(f); } };
    if (ng->sys == SYS_AES) { dump(".va", ng->vroma, ng->vroma_size); dump(".vb", ng->vromb, ng->vromb_size); }
    else { dump(".va", ng->pcm, sizeof ng->pcm); dump(".vb", ng->pcm, sizeof ng->pcm); }
}

/* two YM clocks (one Z80 cycle): timers, and a sample whenever one is complete, so register writes and the
   timer B prescaler phase (ymfm counts it in samples) come at the right clock */
static inline void ym_clock2(void)
{
    ym_clocks += 2;
    ym_timers(2);
    ym_acc += 2;
    if (ym_acc >= ym_div) {
        ym_acc -= ym_div;
        ymfm::ym2610::output_data o;
        ym->generate(&o, 1);
        if (ymlog_out) { int32_t v[3] = { o.data[0], o.data[1], o.data[2] }; std::fwrite(v, 4, 3, ymlog_out); }
        /* FM and ADPCM plus the SSG, which ymfm delivers at the core's scale (jt12_top.v: snd = fm + psg << 5) */
        d1_push(o.data[0] + o.data[2], o.data[1] + o.data[2]);
    }
}

/* Memory and I/O for the bus cycle a Z80 tick has just driven. */
static inline uint64_t z80_bus(uint64_t pins)
{
    if (pins & Z80_MREQ) {
        uint16_t a = Z80_GET_ADDR(pins);
        if (ng->sys == SYS_AES) {
            if (pins & Z80_RD) { uint8_t *p = cart_z80_ptr(a, false); Z80_SET_DATA(pins, p ? *p : 0xFF); }
            else if (pins & Z80_WR) { uint8_t *p = cart_z80_ptr(a, true); if (p) *p = Z80_GET_DATA(pins); }
        }
        else if (pins & Z80_RD) { Z80_SET_DATA(pins, ng->z80ram[a]); }
        else if (pins & Z80_WR) { ng->z80ram[a] = Z80_GET_DATA(pins); }
    } else if (pins & Z80_IORQ) {
        uint8_t port = (uint8_t)Z80_GET_ADDR(pins);
        if (pins & Z80_M1) { Z80_SET_DATA(pins, 0xFF); }
        else if (pins & Z80_RD) { Z80_SET_DATA(pins, io_read(port, Z80_GET_ADDR(pins))); }
        else if (pins & Z80_WR) { io_write(port, Z80_GET_DATA(pins)); }
    }
    return pins;
}

/* The rest of the sound board for one Z80 tick c of the current line: queued 68000 commands
   are delivered, then the NMI and INT inputs the Z80 sees in that tick are returned. */
static int line_qi;
static inline uint64_t z80_inputs(int c)
{
    while (line_qi < ncmdq && cmdq[line_qi].at <= c) { ng->sound_cmd = cmdq[line_qi].cmd; nmi_pending = true; line_qi++; }
    return (nmi_pending && nmi_enabled ? Z80_NMI : 0) | (ymif.irq ? Z80_INT : 0);
}

#ifdef NGL_Z80_NATIVE
/* Native execution. A native function runs one whole instruction. The board is brought up to
   date lazily: before an I/O cycle (up to and including that tick, as in the per-tick loop:
   Z80 tick, YM clocks, then the bus) and around the final fetch, whose interrupt check sees
   the inputs up to the previous tick. The Neo Geo never asserts WAIT, so no phase waits. */
static int world_c;                       /* next tick of the line whose board part is pending */
static uint64_t world_in[Z80_CYC_PER_LINE];
static uint64_t z80_native_ticks_run, z80_native_instructions, z80_native_chained;
static uint64_t z80_dispatch_attempts;
static uint64_t nat_log_out[64], nat_log_bus[64];
static int nat_log_n;

static inline void world_to(int t)
{
#ifdef NGL_GLES3
    if (world_c > t) return;
    /* Fast batched path: advance multiple Z80 ticks at once when no 68k command, YM timer expiry,
       or YM sample boundary falls inside [world_c, t]. Bit-exact with the 1-tick loop. */
    while (world_c <= t) {
        if (line_qi >= ncmdq) {
            int rem = t - world_c + 1;
            int max_clk = ym_div - ym_acc - 1;
            if (ymif.timer[0] >= 0 && ymif.timer[0] - 1 < max_clk) max_clk = ymif.timer[0] - 1;
            if (ymif.timer[1] >= 0 && ymif.timer[1] - 1 < max_clk) max_clk = ymif.timer[1] - 1;
            int batch = max_clk >> 1;
            if (batch >= 2) {
                if (batch > rem) batch = rem;
                const uint64_t in = (nmi_pending && nmi_enabled ? Z80_NMI : 0) | (ymif.irq ? Z80_INT : 0);
                const uint64_t rising_nmi = in & ~z80.pins & Z80_NMI;
                z80.int_bits = ((z80.int_bits | rising_nmi) & Z80_NMI) | (in & Z80_INT);
                z80.pins = (z80.pins & ~(Z80_NMI | Z80_INT)) | in;
                int clk = batch << 1;
                ym_clocks += (uint64_t)clk;
                ym_acc += clk;
                if (ymif.timer[0] >= 0) ymif.timer[0] -= clk;
                if (ymif.timer[1] >= 0) ymif.timer[1] -= clk;
                world_c += batch;
                world_in[world_c - 1] = in;
                continue;
            }
        }
        const uint64_t in = z80_inputs(world_c);
        world_in[world_c] = in;
        /* the interrupt latch of the core's tick epilogue (rising NMI edge, INT level) */
        const uint64_t rising_nmi = in & ~z80.pins & Z80_NMI;
        z80.int_bits = ((z80.int_bits | rising_nmi) & Z80_NMI) | (in & Z80_INT);
        z80.pins = (z80.pins & ~(Z80_NMI | Z80_INT)) | in;
        ym_clock2();
        world_c++;
    }
#else
    for (; world_c <= t; world_c++) {
        const uint64_t in = z80_inputs(world_c);
        world_in[world_c] = in;
        /* the interrupt latch of the core's tick epilogue (rising NMI edge, INT level) */
        const uint64_t rising_nmi = in & ~z80.pins & Z80_NMI;
        z80.int_bits = ((z80.int_bits | rising_nmi) & Z80_NMI) | (in & Z80_INT);
        z80.pins = (z80.pins & ~(Z80_NMI | Z80_INT)) | in;
        ym_clock2();
    }
#endif
}

static inline uint64_t z80n_end_tick(uint64_t out)
{
    if ((out & Z80_IORQ) && !(out & Z80_M1) && (out & (Z80_RD | Z80_WR))) world_to(nat_t);
    const uint64_t bus = z80_bus(out);
    if (z80_aot_verify && nat_log_n < 64) { nat_log_out[nat_log_n] = out; nat_log_bus[nat_log_n] = bus; nat_log_n++; }
    nat_t++;
    return bus;
}

static inline uint64_t z80n_tick(z80_t *, uint64_t pins)
{
    return z80n_end_tick(pins);
}

static inline uint64_t z80n_fetch(z80_t *cpu, uint64_t pins)
{
    world_to(nat_t - 1);
    return _z80_fetch(cpu, pins);
}

static inline uint64_t z80n_last(z80_t *cpu, uint64_t pins)
{
    world_to(nat_t);
    pins = (pins & ~(Z80_NMI | Z80_INT)) | world_in[nat_t];
    cpu->pins = pins;
    return z80n_end_tick(pins);
}

/* Direct continuation into a successor instruction. Verify mode returns to the dispatch loop
   after every instruction so that each one is replayed on the reference core. */
static inline bool z80n_can_chain(const z80_t *cpu)
{
    return cpu->step == Z80_M1_T2 && !cpu->prefix_active && !z80_aot_verify;
}

static inline uint64_t z80n_chain(z80_t *cpu, uint64_t pins, Z80NativeFn next)
{
    z80_native_instructions++;
    z80_native_chained++;
    return next(cpu, pins);
}

#ifndef NGL_AOT_ONLY_Z80
/* Verify mode: replay the instruction on the reference core with the recorded inputs and bus
   data, and compare every driven bus cycle and the final CPU state. */
static void z80n_verify(const z80_t &before, uint64_t entry, int t0, uint16_t address)
{
    z80_t reference = before;
    uint64_t p = entry;
    bool ok = nat_log_n == nat_t - t0;
    for (int i = 0; ok && i < nat_log_n; i++) {
        const uint64_t in = (p & ~(Z80_NMI | Z80_INT)) | world_in[t0 + i];
        const uint64_t out = z80_tick(&reference, in);
        const uint64_t mask = ~(Z80_NMI | Z80_INT);
        if ((out & mask) != (nat_log_out[i] & mask)) ok = false;
        p = nat_log_bus[i];
    }
    if (!ok || std::memcmp(&reference, &z80, sizeof z80) != 0) {
        port_log("Z80 native mismatch: instruction %04x, line tick %d (frame %llu line %d)\n", address, t0,
                 (unsigned long long)ng->frame, ng->vpos);
        std::exit(2);
    }
}

#endif
/* Runs native instructions from tick c while they fit into the line; returns the next tick. */
static int z80_run_native(int c)
{
    nat_t = c;
    while (z80.step == Z80_M1_T2 && !z80.prefix_active) {
        const uint16_t address = (uint16_t)(z80.pc - 1);
        if (address == z80_watch)
            port_log("Z80 watch %04x after %04x, frame %llu line %d tick %d, SP %04x banks %02x %02x %02x %02x\n",
                     address, z80_previous, (unsigned long long)ng->frame, ng->vpos, nat_t, z80.sp,
                     ng->z80_bank[0], ng->z80_bank[1], ng->z80_bank[2], ng->z80_bank[3]);
        if (!z80_strict) z80_previous = address;
        Z80NativeFn function = nullptr;
        unsigned ticks = 0;
        z80_dispatch_attempts++;
        if (const Z80AotInstruction *instruction = z80_aot_lookup(address)) {
            function = instruction->native;          /* any ROM or RAM location */
            ticks = instruction->native_ticks;
        }
        if (!function || nat_t + ticks > Z80_CYC_PER_LINE) break;
        const int t0 = nat_t;
#ifndef NGL_AOT_ONLY_Z80
        z80_t before;
        const uint64_t entry = pins;
        if (z80_aot_verify) { before = z80; nat_log_n = 0; }
#endif
        pins = function(&z80, pins);
#ifndef NGL_AOT_ONLY_Z80
        if (z80_aot_verify) z80n_verify(before, entry, t0, address);
#endif
        z80_native_instructions++;
        z80_native_ticks_run += (uint64_t)(nat_t - t0);
    }
    z80_aot_origin = Z80_AOT_NO_ORIGIN;
    return nat_t;
}
#endif

extern "C" void sound_run_line(void)
{
    if (!ng->z80_reset) {
        line_qi = 0;
#ifdef NGL_Z80_NATIVE
        world_c = 0;
#endif
        for (int c = 0; c < Z80_CYC_PER_LINE; c++) {
#ifdef NGL_Z80_NATIVE
            if (z80_native_on && z80_aot_active && z80.step == Z80_M1_T2 && !z80.prefix_active) {
                const int next = z80_run_native(c);
                if (next != c) { c = next - 1; continue; }
            }
#endif
            const uint64_t in = z80_inputs(c);
            pins = (pins & ~(Z80_NMI | Z80_INT)) | in;
#ifdef NGL_Z80_AOT_SOURCE
            pins = step_z80(pins);
#else
            pins = z80_tick(&z80, pins);
#endif
            ym_clock2();                             /* YM clock = 2 x Z80 clock */
            pins = z80_bus(pins);
#ifdef NGL_Z80_NATIVE
            world_in[c] = in;
            world_c = c + 1;
#endif
        }
        int qi = line_qi;
        for (; qi < ncmdq; qi++) { ng->sound_cmd = cmdq[qi].cmd; nmi_pending = true; }
        /* NMI is edge-triggered: release the pin after acceptance */
        if (!(nmi_pending && nmi_enabled)) pins &= ~Z80_NMI;
    }
    else for (int qi = 0; qi < ncmdq; qi++) { ng->sound_cmd = cmdq[qi].cmd; nmi_pending = true; }
    ncmdq = 0;
    if (ng->z80_reset) for (int c = 0; c < Z80_CYC_PER_LINE; c++) ym_clock2();   /* the YM runs on while the Z80
                                                                                    is held in reset */
}

static void cdda_next(int32_t *l, int32_t *r)
{
    *l = *r = 0;
    if (!ng->cdda_track || ng->cdda_paused) return;
    if (cd_idx >= cd_avail) {
        if (ng->cdda_pos >= ng->cdda_len) {
            if (ng->cdda_loop) ng->cdda_pos = 0;
            else { ng->cdda_track = 0; return; }
        }
        uint32_t n = ng->cdda_len - ng->cdda_pos;
        if (n > 8) n = 8;
        size_t got = disc_read_audio(ng->cdda_start + ng->cdda_pos, n, cd_buf);
        if (!got) { ng->cdda_track = 0; return; }
        ng->cdda_pos += (uint32_t)got;
        cd_avail = (int)got * 588;
        cd_idx = 0;
    }
    *l = cd_buf[cd_idx * 2];
    *r = cd_buf[cd_idx * 2 + 1];
    cd_idx++;
}

static inline int16_t clamp16(int32_t v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

/* At the end of the frame: resample the YM buffer to 44.1 kHz and mix with CD-DA. */
extern "C" void sound_end_frame(void)
{
    const double per_frame = (double)OUT_RATE * LINES_PER_FRAME * Z80_CYC_PER_LINE / Z80_CLOCK;
    out_acc += per_frame;
    int n_cd = (int)out_acc;                 /* nominal samples: CD-DA input and the output of headless runs */
    out_acc -= n_cd;
    int n = n_cd;
    int64_t step = rs_step;
    if (rs_live) {
        out_acc_live += per_frame * rs_ratio;
        n = (int)out_acc_live;
        out_acc_live -= n;
        step = (int64_t)((double)rs_step / rs_ratio + 0.5);
    }
    static int32_t cd_frame[4096 * 2];
    if (n_cd > 4096) n_cd = 4096;
    for (int i = 0; i < n_cd; i++) cdda_next(&cd_frame[i * 2], &cd_frame[i * 2 + 1]);
    size_t in_n = ym_buf.size() / 2;
    /* input index c: below RS_HIST the history, then this frame's samples */
    auto ym_in = [&](size_t c, int ch) { return c < RS_HIST ? rs_hist[c * 2 + ch] : ym_buf[(c - RS_HIST) * 2 + ch]; };
    auto cd_in = [&](size_t c, int ch) { return c < RS_HIST ? cd_hist[c * 2 + ch] : cd_frame[(c - RS_HIST) * 2 + ch]; };
    const int64_t cd_step = rs_live ? (int64_t)((double)RS_ONE / rs_ratio + 0.5) : RS_ONE;
    for (int i = 0; i < n; i++) {
        int32_t yl = 0, yr = 0, cl, cr;
        if (in_n) { rs_sample(rs_kernel, rs_pos, in_n, ym_in, &yl, &yr); rs_pos += step; }
        if (rs_live) { rs_sample(cd_kernel, cd_pos, (size_t)n_cd, cd_in, &cl, &cr); cd_pos += cd_step; }
        else if (i < n_cd) { cl = cd_frame[i * 2]; cr = cd_frame[i * 2 + 1]; }
        else cl = cr = 0;
        size_t next = (ring_w + 2) % out_ring.size();
        if (next == ring_r) break; /* buffer full */
        /* as the MiSTer core: the YM2610 and the CD audio added 1:1 and halved (neogeo.sv: AUDIO_L =
           (snd_left + CD_AUDIO_L) [16:1]); a cartridge system has no CD audio */
        out_ring[ring_w] = clamp16((yl + cl) >> 1);
        out_ring[ring_w + 1] = clamp16((yr + cr) >> 1);
        ring_w = next;
    }
    if (in_n) rs_advance(rs_hist, &rs_pos, in_n, ym_in);
    if (rs_live && n_cd) rs_advance(cd_hist, &cd_pos, (size_t)n_cd, cd_in);
    ym_buf.clear();
}

extern "C" int sound_fetch(int16_t *out, int max_frames)
{
    int n = 0;
    while (n < max_frames && ring_r != ring_w) {
        out[n * 2] = out_ring[ring_r];
        out[n * 2 + 1] = out_ring[ring_r + 1];
        ring_r = (ring_r + 2) % out_ring.size();
        n++;
    }
    return n;
}

extern "C" void sound_stats(void)
{
    port_log("Sound: %lu commands, %lu NMI acknowledges, %lu YM writes, Z80 PC=%04x\n",
             snd_stat_cmd, snd_stat_nmi_ack, snd_stat_ymw, z80.pc);
#ifdef NGL_Z80_AOT_SOURCE
    port_log("Z80 fixed ROM AOT: %llu compiled bodies, %llu AOT ticks, %llu reference ticks%s\n",
             (unsigned long long)z80_aot_bodies, (unsigned long long)z80_aot_ticks,
             (unsigned long long)z80_reference_ticks, z80_aot_verify ? " (AOT ticks verified)" : "");
    port_log("Z80 AOT interrupt entries: %llu\n", (unsigned long long)z80_aot_interrupts);
    z80_profile_write();
#ifdef NGL_Z80_NATIVE
    /* A failed whole-instruction lookup can still execute as several phases. */
    port_log("Z80 dispatch: %llu instruction attempts, %llu instruction calls, %llu phase calls\n",
             (unsigned long long)z80_dispatch_attempts,
             (unsigned long long)(z80_native_instructions - z80_native_chained),
             (unsigned long long)z80_aot_ticks);
    port_log("Z80 native: %llu instructions (%llu chained), %llu ticks\n",
             (unsigned long long)z80_native_instructions, (unsigned long long)z80_native_chained,
             (unsigned long long)z80_native_ticks_run);
#endif
#endif
}

/* optional tail (0.16): the NMI gate; older states had none and behaved as if it were always enabled */
extern "C" void sound_state_tail(ngstate_t *s)
{
    if (!st_more(s)) { nmi_enabled = true; return; }
    ST_IO(s, nmi_enabled);
}

extern "C" void sound_cdda_flush(void) { cd_avail = cd_idx = 0; }

/* Optional tagged record (0.20): the resampler's state (decimation ring and phase, input history and read
   position), so audio after a load matches an uninterrupted run. Older states lack it and start silent.
   RSMP was written by 0.20 development builds before the decimation step and is still read. */
extern "C" void sound_resampler_state(ngstate_t *s)
{
    constexpr uint32_t tag_v1 = 0x504D5352, tag_v2 = 0x324D5352;   /* RSMP, RSM2 */
    uint32_t tag = tag_v2;
    if (!st_saving(s)) {
        tag = st_peek_tag(s);
        if (tag != tag_v1 && tag != tag_v2) return;
    }
    ST_IO(s, tag);
    ST_IO(s, rs_hist);
    ST_IO(s, rs_pos);
    if (tag == tag_v2) {
        ST_IO(s, d1_ring);
        ST_IO(s, d1_w);
        ST_IO(s, d1_phase);
    }
    if (st_fast(s)) {   /* in-memory states (rollback, run-ahead, rewind): the live CD-DA resampler as well */
        ST_IO(s, cd_hist);
        ST_IO(s, cd_pos);
        ST_IO(s, out_acc_live);
    }
    if (rs_pos < RS_POS0 - ((int64_t)RS_SLACK << 32) || rs_pos > RS_POS0 + ((int64_t)RS_SLACK << 32) ||
        d1_phase < 0 || d1_phase >= D1_FACTOR) st_fail(s);
}

/* Optional origin for a snapshot taken after an instruction changed PC. */
extern "C" void sound_z80_aot_state(ngstate_t *s)
{
    constexpr uint32_t record_tag = 0x4130385A;   /* Z80A */
    uint32_t tag = record_tag;
    uint32_t image_crc = 0;
    uint16_t origin = 0xFFFF;
    if (st_saving(s)) {
#ifdef NGL_Z80_AOT_SOURCE
        if (!z80_aot_active || !z80_aot_needs_origin() || z80_aot_origin == Z80_AOT_NO_ORIGIN) return;
        origin = z80_aot_origin;
        image_crc = z80_aot_crc;
#else
        return;
#endif
    } else if (!st_more(s) || st_peek_tag(s) != record_tag) {
#ifdef NGL_Z80_AOT_SOURCE
        /* Legacy snapshots lack the origin record. JR and DJNZ leave the
           displacement address on the bus until the next fetch, including
           the common final phase of the taken and untaken paths. Recover
           only a matching pretranslated instruction at that address. */
        if (z80_aot_active && !z80.prefix_active && z80_aot_pc_delta(z80.step) == Z80_AOT_PC_CHANGED &&
            (z80.opcode == 0x10 || z80.opcode == 0x18 || (z80.opcode & 0xE7) == 0x20)) {
            const uint16_t operand = Z80_GET_ADDR(pins);
            const uint16_t start = (uint16_t)(operand - 1);
            const uint16_t next = (uint16_t)(operand + 1);
            const auto *instruction = z80_static_lookup(start);
            if (instruction && instruction->opcode == z80.opcode && z80_aot_body_tick(*instruction, z80.step) &&
                (z80.pc == next || z80.pc == (uint16_t)(next + (int8_t)z80.dlatch)))
                z80_aot_origin = start;
        }
#endif
        return;
    }
    ST_IO(s, tag);
    ST_IO(s, image_crc);
    ST_IO(s, origin);
    if (tag != record_tag || origin == 0xFFFF) { st_fail(s); return; }
#ifdef NGL_Z80_AOT_SOURCE
    constexpr uint32_t previous_crc = 0xe3ad6f21u;  // same phases, before CHIPS_Z80_NO_TICK
    if (!st_saving(s) && z80_aot_active && (image_crc == z80_aot_crc || image_crc == previous_crc) &&
        z80_aot_needs_origin())
        z80_aot_origin = origin;
#endif
}

/* save states: Z80, YM2610 (ymfm's own serialisation), timers, partial samples and the CD-DA buffer. Queued
   output samples are not state: they are dropped on load. */
extern "C" void sound_state(ngstate_t *s)
{
#ifdef NGL_Z80_AOT_SOURCE
    if (!st_saving(s)) z80_aot_origin = Z80_AOT_NO_ORIGIN;
#endif
    uint32_t zsize = (uint32_t)sizeof z80;
    ST_IO(s, zsize);
    if (zsize != sizeof z80) { st_fail(s); return; }
    ST_IO(s, z80);
    ST_IO(s, pins);
    ST_IO(s, nmi_pending);
    ST_IO(s, ymif.timer);
    ST_IO(s, ymif.irq);
    ST_IO(s, ym_acc);
    ST_IO(s, out_acc);
    ST_IO(s, cd_buf);
    ST_IO(s, cd_avail);
    ST_IO(s, cd_idx);
    std::vector<uint8_t> ybuf;
    uint32_t ylen = 0;
    if (st_saving(s)) {
        ymfm::ymfm_saved_state ys(ybuf, true);
        ym->save_restore(ys);
        ylen = (uint32_t)ybuf.size();
    }
    ST_IO(s, ylen);
    if (ylen > (1u << 20)) { st_fail(s); return; }
    ybuf.resize(ylen);
    st_io(s, ybuf.data(), ylen);
    if (!st_saving(s)) {
        ymfm::ymfm_saved_state ys(ybuf, false);
        ym->save_restore(ys);
        ym_buf.clear();
        rs_reset();               /* restored by sound_resampler_state when the state has it */
        ring_r = ring_w;
    }
}
