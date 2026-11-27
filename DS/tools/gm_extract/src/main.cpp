// ============================================================================
// gm_extract  --  GM SoundFont -> iFFT_Orgel voice_table generator (C++ / CMake)
//
// [DS port] Copied from ghostinkoma/iFFT_MIDI tools/gm_voice_extract (MIT License).
//   Changes are marked "[DS port]":
//     - loudness model (--loudness program|voice, default program). See "loudness model".
//     - writes loudness_report.txt into the output directory.
//     - peak search around each harmonic (--no-peak-search to disable).
//     - analysis sample rate (--sr N, default 22050 = original).
//   With --loudness voice the output is byte-identical to the original tool.
//
//   GeneralUser-GS.sf2  (or any GM .sf2)
//     -> render every required note via TinySoundFont (vendored tsf.h, no deps)
//     -> auto-detect sustained vs. decay from the RMS envelope
//     -> extract harmonic amplitudes at h*f0 via windowed Goertzel (exact freq)
//     -> RMS / equal-loudness normalize each voice
//        (fixes "trumpet too quiet" + "piano clips": every voice ends up the
//         same perceived loudness, so per-category runtime gains sit at ~1.0)
//     -> emit voices/voice_table.h, voices/voice_harm_data.h, voice_table.cpp
//
// Sample-density policy (data-size reduction):
//   * Piano family (GM prog 0-7) : per-NOTE (stride 1) over A0..C8  -> dense
//   * Decay-type instruments     : a few per octave (stride 6)      -> medium
//   * Sustained instruments      : ~1 per octave   (stride 12)      -> sparse
//   Percussion is NOT generated here (handled by the separate ADPCM engine);
//   a single silent placeholder voice is emitted so firmware keeps compiling.
//
// Pitch is taken from the MIDI note at runtime, so a per-octave sample is
// pitch-shifted with zero artifacts; only the harmonic ratios are reused.
//
// NOTE: TinySoundFont does not implement SF2 modulators. GeneralUser GS uses
// them; timbres render close but not identically to a fully compliant synth.
// This matches the prior Python build exactly. For maximum fidelity a future
// "render via FluidSynth WAVs" input mode can be added.
// ============================================================================

#include <cstdio>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <filesystem>
#include <array>
#include <cstdlib>

#define TSF_IMPLEMENTATION
#include "third_party/tsf.h"

namespace fs = std::filesystem;

// ---- analysis / format constants -------------------------------------------
static const double PI            = 3.14159265358979323846;
// [DS port] SR / NYQUIST / ANALYSIS_WIN can be changed with --sr (the DS outputs 32728 Hz).
//   ANALYSIS_WIN keeps the same duration as the original (8192 samples at 22050 Hz = 372 ms).
static int          SR            = 22050;     // == firmware CFG_SAMPLE_RATE
static double       NYQUIST       = SR / 2.0;
static int          HARM_MAX      = 64;        // == firmware VOICE_HARM_MAX  ([DS port] --harm-max N で変更可)
static int          ANALYSIS_WIN  = 8192;      // harmonic-analysis window
static const double ATTACK_SKIP_S = 0.06;      // skip initial transient
static const double HOLD_S        = 1.6;
static const double REL_S         = 0.5;
static const double SIGNAL_RMS_TARGET = 4200.0;// equal-loudness target (int16)
static const int    HARM_CLIP     = 20000;     // clamp one harmonic bin

static const int PIANO_LO = 21, PIANO_HI = 108;   // A0..C8 per-note
static const int NOTE_LO  = 24, NOTE_HI  = 96;    // C1..C7 for other programs

static const char* CAT_NAMES[17] = {
    "Piano","Chroma","Organ","Guitar","Bass","Strings","Ensmbl","Brass",
    "Reed","Pipe","SynLd","SynPd","SynFX","Ethnic","Perc","SFX","Drum"};

// ---- IMA-ADPCM 4-bit tables (standard, used by encoder and firmware decoder) ----
static const int8_t ima_index_table[16] = {
    -1,-1,-1,-1, 2, 4, 6, 8, -1,-1,-1,-1, 2, 4, 6, 8
};
static const int16_t ima_step_table[89] = {
        7,    8,    9,   10,   11,   12,   13,   14,   16,   17,
       19,   21,   23,   25,   28,   31,   34,   37,   41,   45,
       50,   55,   60,   66,   73,   80,   88,   97,  107,  118,
      130,  143,  157,  173,  190,  209,  230,  253,  279,  307,
      337,  371,  408,  449,  494,  544,  598,  658,  724,  796,
      876,  963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
     2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
     5894, 6484, 7132, 7845, 8630, 9493,10442,11487,12635,13899,
    15289,16818,18500,20350,22385,24623,27086,29794,32767
};

static const int    DRUM_NOTE_LO   = 27;   // GM drum kit lowest note
static const int    DRUM_NOTE_HI   = 87;   // GM drum kit highest note
static const double DRUM_RENDER_S  = 1.0;  // render up to 1.0s of drum tail
static const double DRUM_RELEASE_S = 0.2;  // a little post-noteoff tail

static int gm_category(int prog) { return std::min(prog / 8, 15); }

// ---- [DS port] loudness model ------------------------------------------------
// Original: every voice normalized to the same plain RMS (SIGNAL_RMS_TARGET).
//   -> the SF2's natural level change across the keyboard is lost, and voices
//      whose energy sits at 1-4 kHz (e.g. piano C6+) sound too loud.
// DS port ("program" mode, default):
//   * ONE gain per program, measured at a reference note (C4). All notes of the
//     program get the same gain, so the SF2's key scaling is preserved.
//   * Programs are matched by K-weighted level (ITU-R BS.1770 pre-filter:
//     ~+4 dB high shelf above 2 kHz, high-pass below ~40 Hz) instead of plain RMS.
//   * The target K-level is the K-level of piano C4 under the original
//     normalization, so the overall loudness (CFG_MASTER_GAIN) stays the same.
enum LoudnessMode { LOUD_VOICE_RMS, LOUD_PROGRAM_K };
static LoudnessMode g_loudness = LOUD_PROGRAM_K;
static const double VOICE_RMS_MAX = 4200.0 * 2.0;   // safety cap (+6 dB over the old per-voice RMS)
static const int    REF_NOTE      = 60;             // C4

// |H(f)| of the BS.1770 K-weighting filter (both biquads, 48 kHz coefficients)
static double kweight(double f) {
    auto mag = [](const double b[3], const double a[3], double w) {
        double cr = std::cos(w), ci = -std::sin(w), c2r = std::cos(2*w), c2i = -std::sin(2*w);
        double nr = b[0] + b[1]*cr + b[2]*c2r, ni = b[1]*ci + b[2]*c2i;
        double dr = a[0] + a[1]*cr + a[2]*c2r, di = a[1]*ci + a[2]*c2i;
        return std::sqrt((nr*nr + ni*ni) / (dr*dr + di*di));
    };
    static const double b1[3] = { 1.53512485958697, -2.69169618940638, 1.19839281085285 };
    static const double a1[3] = { 1.0, -1.69065929318241, 0.73248077421585 };
    static const double b2[3] = { 1.0, -2.0, 1.0 };
    static const double a2[3] = { 1.0, -1.99004745483398, 0.99007225036621 };
    double w = 2.0 * 3.14159265358979323846 * f / 48000.0;
    return mag(b1, a1, w) * mag(b2, a2, w);
}

// K-weighted RMS of a harmonic spectrum (amps[h] at h*f0)
static double k_level(const std::vector<double>& amps, double f0) {
    double ss = 0;
    for (size_t h = 1; h < amps.size(); ++h) {
        double v = amps[h] * kweight(h * f0);
        ss += v * v;
    }
    return std::sqrt(0.5 * ss) + 1e-9;
}
static double midi_to_hz(int note) { return 440.0 * std::pow(2.0, (note - 69) / 12.0); }

// ---- drum stream model (used by emit + main loop) -------------------------
struct DrumEntry {
    uint32_t offset = 0;
    uint32_t length = 0;          // decoded sample count
    int16_t  init_predictor = 0;
    uint8_t  init_step_index = 0;
    uint8_t  used = 0;
};

struct AdpcmBlock {
    std::vector<uint8_t> bytes;   // packed nibbles (low first, then high)
    uint32_t num_samples = 0;
    int16_t  init_predictor = 0;
    uint8_t  init_step_index = 0;
};

// ---- IMA-ADPCM 4-bit encoder ----------------------------------------------
static AdpcmBlock ima_adpcm_encode(const std::vector<int16_t>& pcm) {
    AdpcmBlock r;
    r.num_samples = (uint32_t)pcm.size();
    r.bytes.assign((pcm.size() + 1) / 2, 0);
    int predictor = 0;
    int step_index = 0;
    r.init_predictor  = 0;
    r.init_step_index = 0;
    for (size_t i = 0; i < pcm.size(); ++i) {
        int diff = (int)pcm[i] - predictor;
        int nibble = 0;
        if (diff < 0) { nibble = 8; diff = -diff; }
        int step  = ima_step_table[step_index];
        int delta = step >> 3;
        if (diff >= step) { nibble |= 4; diff -= step; delta += step; }
        step >>= 1;
        if (diff >= step) { nibble |= 2; diff -= step; delta += step; }
        step >>= 1;
        if (diff >= step) { nibble |= 1; delta += step; }
        predictor += (nibble & 8) ? -delta : delta;
        if (predictor >  32767) predictor =  32767;
        if (predictor < -32768) predictor = -32768;
        step_index += ima_index_table[nibble];
        if (step_index <  0) step_index = 0;
        if (step_index > 88) step_index = 88;
        if (i & 1) r.bytes[i/2] |= (uint8_t)((nibble & 0x0F) << 4);
        else       r.bytes[i/2]  = (uint8_t)( nibble & 0x0F);
    }
    return r;
}

// trim leading/trailing near-silence, peak-normalize, return int16 PCM
static std::vector<int16_t> trim_norm_pcm(const std::vector<float>& x, int sr) {
    double peak = 0;
    for (float v : x) peak = std::max(peak, (double)std::fabs(v));
    if (peak < 1e-4) return {};
    double thresh = peak * 0.01;
    size_t start = 0;
    while (start < x.size() && std::fabs(x[start]) <= thresh) ++start;
    int win = std::max(1, sr / 40);   // 25ms
    size_t end = x.size();
    while (end > start + (size_t)win) {
        double s = 0;
        for (size_t k = end - win; k < end; ++k) s += std::fabs(x[k]);
        if (s / win > thresh) break;
        end -= (size_t)win;
    }
    if (end <= start) return {};
    double k = 0.85 / peak * 32767.0;
    std::vector<int16_t> out;
    out.reserve(end - start);
    for (size_t i = start; i < end; ++i) {
        long v = std::lround(x[i] * k);
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        out.push_back((int16_t)v);
    }
    return out;
}

// ---- drum-mode renderer (separate from melodic Renderer; runs at drum_sr) --
struct DrumRenderer {
    tsf* g = nullptr;
    int  sr;
    DrumRenderer(const std::string& sf2_path, int sample_rate) : sr(sample_rate) {
        g = tsf_load_filename(sf2_path.c_str());
        if (!g) { fprintf(stderr,"ERROR: cannot load SF2 (drum): %s\n", sf2_path.c_str()); exit(1); }
        tsf_set_output(g, TSF_MONO, sr, 0.0f);
    }
    ~DrumRenderer() { if (g) tsf_close(g); }
    std::vector<float> render(int note, int vel = 110) {
        tsf_reset(g);
        // bank 128 preset 0 (Standard Drum Kit). The 4th arg = midiDrums flag.
        tsf_channel_set_presetnumber(g, 0, 0, 1);
        int nh = (int)(sr * DRUM_RENDER_S);
        int nr = (int)(sr * DRUM_RELEASE_S);
        std::vector<float> out(nh + nr, 0.0f);
        tsf_channel_note_on(g, 0, note, vel / 127.0f);
        tsf_render_float(g, out.data(), nh, 0);
        tsf_channel_note_off(g, 0, note);
        tsf_render_float(g, out.data() + nh, nr, 0);
        return out;
    }
};

// Release time constant (ms) used after note-off for SUSTAINED voices.
// (Decay voices use the firmware's DAMPER_TAU_MS instead, so this is irrelevant.)
// Values picked for musical naturalness: brass/organ cut fast, pads/strings tail longer.
static double release_tau_for_category(int cat) {
    switch (cat) {
        case 5:  case 6:  return 300.0;  // Strings, Ensemble
        case 8:  case 9:  return 180.0;  // Reed, Pipe (woodwinds)
        case 11:          return 600.0;  // Synth Pad
        case 12:          return 400.0;  // Synth FX
        default:          return 200.0;  // Organ, Brass, Lead, Ethnic, others
    }
}

// ---------------------------------------------------------------------------
struct VoiceMetaRow {
    std::string name; double base_hz; double tau; int nh; int sustained; int cat; uint32_t off;
};

struct Builder {
    std::vector<int16_t>     harm;
    std::vector<VoiceMetaRow> meta;
    std::vector<int16_t>     late;     // [DS port] B: same layout as harm (second window)
    std::vector<double>      inharm;   // [DS port] C: per voice
    int add(const std::string& name, int note, int nh, bool sustained, int cat,
            const std::vector<int16_t>& block, double tau,
            const std::vector<int16_t>* late_block = nullptr, double B = 0.0) {
        uint32_t off = (uint32_t)harm.size();
        harm.insert(harm.end(), block.begin(), block.end());   // length nh+1
        const std::vector<int16_t>& lb = late_block ? *late_block : block;
        late.insert(late.end(), lb.begin(), lb.end());
        inharm.push_back(B);
        meta.push_back({name, midi_to_hz(note), tau, nh, sustained ? 1 : 0, cat, off});
        return (int)meta.size() - 1;
    }
};

// ---- renderer (TinySoundFont) ----------------------------------------------
struct Renderer {
    tsf* g = nullptr;
    explicit Renderer(const std::string& path) {
        g = tsf_load_filename(path.c_str());
        if (!g) { fprintf(stderr, "ERROR: cannot load SF2: %s\n", path.c_str()); exit(1); }
        tsf_set_output(g, TSF_MONO, SR, 0.0f);   // 0 dB; we normalize ourselves
    }
    ~Renderer() { if (g) tsf_close(g); }

    bool has_preset(int prog) const { return tsf_get_presetindex(g, 0, prog) >= 0; }

    std::vector<float> render(int prog, int note, int vel = 110) {
        tsf_reset(g);
        tsf_channel_set_presetnumber(g, 0, prog, 0);
        int nh = (int)(SR * HOLD_S), nr = (int)(SR * REL_S);
        std::vector<float> out(nh + nr, 0.0f);
        tsf_channel_note_on(g, 0, note, vel / 127.0f);
        tsf_render_float(g, out.data(), nh, 0);
        tsf_channel_note_off(g, 0, note);
        tsf_render_float(g, out.data() + nh, nr, 0);
        return out;
    }
};

// ---- envelope / detection --------------------------------------------------
static std::vector<double> env_rms(const std::vector<float>& x, int win = 512) {
    int n = (int)x.size() / win;
    std::vector<double> e(std::max(n, 1), 0.0);
    for (int i = 0; i < n; ++i) {
        double s = 0; for (int k = 0; k < win; ++k) { double v = x[i*win+k]; s += v*v; }
        e[i] = std::sqrt(s / win + 1e-12);
    }
    return e;
}

static double estimate_tau_ms(const std::vector<double>& env, int win = 512) {
    if (env.size() < 4) return 1000.0;
    int pk = (int)(std::max_element(env.begin(), env.end()) - env.begin());
    int m = (int)env.size() - pk;
    if (m < 4 || env[pk] <= 0) return 1000.0;
    // least-squares slope of log(env) vs time(s)
    double sx=0, sy=0, sxx=0, sxy=0; int N=0;
    double floor_v = env[pk] * 1e-3;
    for (int i = 0; i < m; ++i) {
        double t = i * (double)win / SR;
        double y = std::log(std::max(env[pk+i], floor_v));
        sx += t; sy += y; sxx += t*t; sxy += t*y; ++N;
    }
    double denom = N*sxx - sx*sx;
    if (std::fabs(denom) < 1e-12) return 5000.0;
    double slope = (N*sxy - sx*sy) / denom;
    if (slope >= -1e-4) return 5000.0;
    double tau = -1.0/slope * 1000.0;
    return std::min(std::max(tau, 50.0), 5000.0);
}

// ---- harmonic extraction (windowed Goertzel at exact h*f0) -----------------
// [DS port] onset_rms: RMS of the HARMONIC content at the note onset, in sample units.
//   The firmware starts every note at env = 1 and then multiplies by exp(-t/tau), so the
//   voice level must be the harmonic level at t = 0. The analysis window (60 ms .. 432 ms)
//   sees an already decayed note, so for decaying voices the window level is divided by
//   the Hann-weighted mean of exp(-t/tau) over the window (same decay model as the firmware).
//   (A plain peak RMS of the waveform was tried first, but it includes the hammer / pluck
//    noise that the additive synth cannot reproduce, so it over-estimates high notes.)
// [DS port] late: harmonic amplitudes in a SECOND window right after the first one
//   (window centres: T_EARLY_MS / T_LATE_MS), converted to the same "onset" scale as amps:
//   if a harmonic decays exactly like the whole note (tau), late[h] == amps[h]; if it decays
//   faster (high piano partials), late[h] < amps[h]. The firmware interpolates between them.
// [DS port] inharm: inharmonicity coefficient B (piano only): f_h = h f0 sqrt((1+B h^2)/(1+B)).
struct Analysis {
    std::vector<double> amps; int nh; bool sustained; double tau; double sig_rms; double onset_rms;
    std::vector<double> late; double inharm = 0.0;
    double inharm_raw = 0.0;    // B fitted on this note alone (before keyboard smoothing)
};
// analysis options ([DS port])
struct AnalyzeOpt {
    bool force_decay = false;   // A: piano family is always a decaying voice
    bool inharm = false;        // C: estimate B and measure partials at the stretched positions
    double fixed_B = -1.0;      // C: >= 0 -> use this B (keyboard-smoothed) instead of this note's own fit
};

static double goertzel_mag(const std::vector<double>& wx, double freq) {
    double w0 = 2.0 * PI * freq / SR;
    double coeff = 2.0 * std::cos(w0);
    double s_prev = 0, s_prev2 = 0;
    for (double v : wx) { double s = v + coeff*s_prev - s_prev2; s_prev2 = s_prev; s_prev = s; }
    double power = s_prev2*s_prev2 + s_prev*s_prev - coeff*s_prev*s_prev2;
    return std::sqrt(std::max(power, 0.0));
}

// ---- [DS port] peak search around each harmonic -------------------------------
// The original measures each harmonic exactly at h*f0. With an 8192-point Hann window
// (main lobe about +-5 Hz) a partial that is a little off (SF2 stretch tuning of high
// piano notes, piano inharmonicity, fine-tune of samples) is missed almost completely
// (e.g. 10 cents at C6 = 6 Hz). Instead, take a zero-padded FFT of the windowed segment
// and use the largest magnitude within +-SEARCH_CENTS of h*f0 (never more than 0.45*f0,
// so the neighbour harmonic is not picked up).
static bool g_peak_search = true;
static const double SEARCH_CENTS = 60.0;
static const int    ZP_N = 65536;            // zero-padded FFT size (0.34 Hz per bin at 22050 Hz)
static double g_last_f1_cents = 0;           // offset of the fundamental found (for the report)
static std::vector<double> g_last_cents;     // [DS port diag] offset of every harmonic found (cents)

static void fft_inplace(std::vector<double>& re, std::vector<double>& im) {
    const int n = (int)re.size();
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (int len = 2; len <= n; len <<= 1) {
        double ang = -2.0 * PI / len;
        double wr = std::cos(ang), wi = std::sin(ang);
        for (int i = 0; i < n; i += len) {
            double cr = 1, ci = 0;
            for (int k = 0; k < len / 2; ++k) {
                int a = i + k, b = a + len / 2;
                double tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr;        im[a] += ti;
                double t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
            }
        }
    }
}

// [DS port] windowed, zero-padded magnitude spectrum of x[start .. start+ANALYSIS_WIN)
static std::vector<double> window_spectrum(const std::vector<float>& x, int start, const std::vector<double>& hann,
                                           std::vector<double>* wx_out) {
    std::vector<double> wx(ANALYSIS_WIN, 0.0);
    for (int n = 0; n < ANALYSIS_WIN; ++n) {
        int idx = start + n;
        double v = (idx < (int)x.size()) ? x[idx] : 0.0;
        wx[n] = v * hann[n];
    }
    std::vector<double> mag;
    if (g_peak_search) {
        std::vector<double> re(ZP_N, 0.0), im(ZP_N, 0.0);
        for (int n = 0; n < ANALYSIS_WIN; ++n) re[n] = wx[n];
        fft_inplace(re, im);
        mag.resize(ZP_N / 2);
        for (int k = 0; k < ZP_N / 2; ++k) mag[k] = std::sqrt(re[k]*re[k] + im[k]*im[k]);
    }
    if (wx_out) *wx_out = std::move(wx);
    return mag;
}

// [DS port] largest magnitude within +-SEARCH_CENTS of fb (never more than 0.45*f0). Returns the bin.
static int peak_bin(const std::vector<double>& mag, double fb, double f0) {
    double half = std::min(fb * (std::pow(2.0, SEARCH_CENTS / 1200.0) - 1.0), 0.45 * f0);
    int k0 = std::max(1, (int)std::floor((fb - half) * ZP_N / SR));
    int k1 = std::min(ZP_N / 2 - 1, (int)std::ceil((fb + half) * ZP_N / SR));
    int best = std::min(ZP_N / 2 - 1, (int)std::lround(fb * ZP_N / SR));
    for (int k = k0; k <= k1; ++k) if (mag[k] > mag[best]) best = k;
    return best;
}

// [DS port] stretched partial number: h * sqrt((1 + B h^2) / (1 + B))  (1 at h = 1)
static double stretch(int h, double B) { return h * std::sqrt((1.0 + B * h * h) / (1.0 + B)); }

// [DS port] mean of exp(-t/tau) over a Hann window starting at sample 'start' (1 for sustained)
static double mean_decay(int start, double tau_ms, bool sustained, const std::vector<double>& hann) {
    if (sustained) return 1.0;
    double wsum = 0, wdecay = 0;
    for (int n = 0; n < ANALYSIS_WIN; ++n) {
        wsum += hann[n];
        wdecay += hann[n] * std::exp(-((double)(start + n) / SR) / (tau_ms / 1000.0));
    }
    return std::max(wdecay / wsum, 1e-6);
}

static Analysis analyze(const std::vector<float>& x, double f0, const std::vector<double>& hann,
                        const AnalyzeOpt& opt = AnalyzeOpt()) {
    Analysis a;
    auto e = env_rms(x);
    double peak = *std::max_element(e.begin(), e.end()) + 1e-12;
    double sus_ratio = e[(int)(e.size()*0.75)] / peak;
    a.sustained = sus_ratio > 0.40;
    // For sustained voices, decay_tau_ms is the firmware's RELEASE time constant
    // (palette_synth.cpp st=3: env *= n.decay). 5000ms = ~5sec tail, pile-up city.
    // For decay voices, decay_tau_ms is the natural hold-decay (estimated below).
    // Sustained release defaults are category-tuned in the main loop after this call.
    a.tau = a.sustained ? 200.0 : estimate_tau_ms(e);
    if (opt.force_decay && a.sustained) {
        // [DS port] A: the piano is never a sustained (organ-like) voice. The original judged the
        // slowly decaying low notes (A0..C#3) as "sustained", so they did not decay while held.
        // Fit the decay only over the held part (before note-off) so the release does not bias it.
        a.sustained = false;
        std::vector<double> held(e.begin(), e.begin() + std::min(e.size(), (size_t)(SR * HOLD_S / 512)));
        a.tau = estimate_tau_ms(held);
    }

    const int start = (int)(SR * ATTACK_SKIP_S);
    std::vector<double> wx;
    auto mag = window_spectrum(x, start, hann, &wx);

    int nh = std::min(HARM_MAX, (int)(NYQUIST / f0));
    nh = std::max(nh, 1);
    a.amps.assign(nh + 1, 0.0);
    std::vector<int> bins(nh + 1, 0);
    for (int h = 1; h <= nh; ++h) {
        double fb = h * f0;
        if (fb >= NYQUIST) { nh = h - 1; a.amps.resize(nh + 1); bins.resize(nh + 1); break; }
        if (!g_peak_search) { a.amps[h] = goertzel_mag(wx, fb); continue; }
        int best = peak_bin(mag, fb, f0);
        bins[h] = best;
        a.amps[h] = mag[best];
        if (h == 1) g_last_f1_cents = 1200.0 * std::log2(((double)best * SR / ZP_N) / f0);
        if ((int)g_last_cents.size() <= h) g_last_cents.resize(h + 1, 0.0);
        g_last_cents[h] = 1200.0 * std::log2(((double)best * SR / ZP_N) / fb);
    }

    // [DS port] C: inharmonicity. Fit B on the partials found above (offset relative to the
    // fundamental, cents ~= 865.6 * B * (h^2 - 1)), then measure again around the stretched
    // positions so that the high partials (more than SEARCH_CENTS off) are not missed.
    if (opt.inharm && g_peak_search && nh >= 3) {
        double amax = 0;
        for (int h = 2; h <= nh; ++h) amax = std::max(amax, a.amps[h]);
        double c1 = g_last_cents.size() > 1 ? g_last_cents[1] : 0.0;
        double sxy = 0, sxx = 0;
        for (int h = 2; h <= std::min(nh, 24); ++h) {
            if (a.amps[h] < amax * 0.01) continue;                  // too weak to trust
            double c = g_last_cents[h];
            if (std::fabs(c) > SEARCH_CENTS - 5) continue;           // hit the search edge
            double w = a.amps[h];
            double xh = 865.6 * (h * h - 1.0);
            sxy += w * xh * (c - c1);
            sxx += w * xh * xh;
        }
        double B = sxx > 0 ? sxy / sxx : 0.0;
        B = std::min(std::max(B, 0.0), 0.02);
        a.inharm_raw = B;
        // [DS port] use the keyboard-smoothed value when given (see smooth_inharm in main)
        if (opt.fixed_B >= 0.0)
            B = opt.fixed_B;
        a.inharm = B;
        if (B > 0) {
            double f1 = (double)bins[1] * SR / ZP_N;                 // measured fundamental
            if (f1 <= 0) f1 = f0;
            for (int h = 1; h <= nh; ++h) {
                double fb = f1 * stretch(h, B);
                if (fb >= NYQUIST) { nh = h - 1; a.amps.resize(nh + 1); bins.resize(nh + 1); break; }
                int best = peak_bin(mag, fb, f0);
                bins[h] = best;
                a.amps[h] = mag[best];
            }
        }
    }

    a.nh = nh;
    double ss = 0; for (int h = 1; h <= nh; ++h) ss += a.amps[h]*a.amps[h];
    a.sig_rms = std::sqrt(0.5 * ss) + 1e-9;

    // [DS port] harmonic level at the onset (see struct Analysis)
    //   Goertzel magnitude of a sinusoid of amplitude A with this window = A * sum(w) / 2
    double wsum = 0;
    for (int n = 0; n < ANALYSIS_WIN; ++n) wsum += hann[n];
    const double m1 = mean_decay(start, a.tau, a.sustained, hann);
    double window_rms = a.sig_rms / (wsum / 2.0);
    a.onset_rms = window_rms / m1;

    // [DS port] B: how each partial decays relative to the whole note, at the time of the second
    //   window centre (T_LATE), on the same "onset" scale as amps.
    //   First version: one more window only. In the low/mid piano, partials often looked LOUDER in the
    //   second window (string beating: the measurement just hit a crest), and the firmware turned that
    //   into a partial that swells and stays -> unnatural "wobble". Now:
    //     - 4 half-overlapping windows (start, +W/2, +W, +3W/2) and a weighted least-squares line through
    //       log(partial / global decay), evaluated at T_LATE (the beating averages out),
    //     - a partial may only get relatively quieter (late <= early), never louder.
    a.late = a.amps;
    if (g_peak_search) {
        const int NW = 4;
        std::vector<std::vector<double>> mags(NW);
        double tk[NW], mk[NW];
        for (int k = 0; k < NW; ++k) {
            int sk = start + k * ANALYSIS_WIN / 2;
            mags[k] = window_spectrum(x, sk, hann, nullptr);
            tk[k] = (sk + ANALYSIS_WIN / 2.0) / SR;          // window centre [s]
            mk[k] = mean_decay(sk, a.tau, a.sustained, hann);
        }
        const double t_late = (start + 1.5 * ANALYSIS_WIN) / SR;
        double amax = 0;
        for (int h = 1; h <= nh; ++h) amax = std::max(amax, a.amps[h]);
        for (int h = 1; h <= nh; ++h) {
            if (a.amps[h] < amax * 1e-4) continue;            // practically silent: keep as is
            double sw = 0, st = 0, sy = 0, stt = 0, sty = 0;
            for (int k = 0; k < NW; ++k) {
                // search only a few bins around the partial found in the first window
                int b = bins[h], best = b;
                for (int q = std::max(1, b - 3); q <= std::min(ZP_N / 2 - 1, b + 3); ++q)
                    if (mags[k][q] > mags[k][best]) best = q;
                double u = mags[k][best] / mk[k];            // partial / global decay
                double y = std::log(std::max(u, amax * 1e-6));
                double w = std::max(mags[k][best], amax * 1e-6);
                sw += w; st += w * tk[k]; sy += w * y; stt += w * tk[k] * tk[k]; sty += w * tk[k] * y;
            }
            double den = sw * stt - st * st;
            double slope = std::fabs(den) > 1e-12 ? (sw * sty - st * sy) / den : 0.0;
            slope = std::min(slope, 0.0);                     // never grows relative to the note
            // amps[h] corresponds to window 0 (centre tk[0]); move along the fitted slope to T_LATE
            a.late[h] = a.amps[h] * std::exp(slope * (t_late - tk[0]));
        }
    }
    return a;
}

// [DS port] centres of the two analysis windows (for the firmware's interpolation)
static double t_early_ms() { return (ATTACK_SKIP_S * SR + ANALYSIS_WIN / 2.0) * 1000.0 / SR; }
static double t_late_ms()  { return t_early_ms() + ANALYSIS_WIN * 1000.0 / SR; }

static std::vector<int16_t> normalize_int16(const std::vector<double>& amps, double sig_rms) {
    double k = SIGNAL_RMS_TARGET / sig_rms;
    std::vector<int16_t> out(amps.size());
    for (size_t i = 0; i < amps.size(); ++i) {
        long v = std::lround(amps[i] * k);
        v = std::max((long)-HARM_CLIP, std::min((long)HARM_CLIP, v));
        out[i] = (int16_t)v;
    }
    out[0] = 0;
    return out;
}

// [DS port] scale the harmonic shape so that the voice RMS becomes target_rms (program mode).
// Voice RMS is capped at VOICE_RMS_MAX.
static bool g_capped;   // set when the cap was hit (for the report)
static std::vector<int16_t> scale_int16(const std::vector<double>& amps, double sig_rms, double target_rms) {
    g_capped = false;
    if (target_rms > VOICE_RMS_MAX) { target_rms = VOICE_RMS_MAX; g_capped = true; }
    double k = target_rms / sig_rms;
    std::vector<int16_t> out(amps.size());
    for (size_t i = 0; i < amps.size(); ++i) {
        long v = std::lround(amps[i] * k);
        v = std::max((long)-HARM_CLIP, std::min((long)HARM_CLIP, v));
        out[i] = (int16_t)v;
    }
    out[0] = 0;
    return out;
}

// ---- code emission ---------------------------------------------------------
static void emit(const std::string& out, const Builder& VB,
                 const std::vector<int>& piano_note_to_voice,
                 const std::vector<int>& gm_program_to_voice,
                 const std::vector<int>& gm_drum_to_voice,
                 const std::vector<std::array<int,5>>& multi,
                 int drum_rate,
                 const std::vector<uint8_t>& drum_bytes,
                 const std::vector<DrumEntry>& drum_map);

// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    std::string sf2, out = "generated";
    std::vector<int> prog_filter;
    std::vector<int> dense_progs;     // [DS port] programs sampled per note (stride 1)
    int decay_stride = 6, sustain_stride = 12;
    int drum_rate = 8000;             // ADPCM source rate (8000 default; try 12000/16000 later)
    bool skip_drums = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if      (a == "--out" && i+1 < argc) out = argv[++i];
        else if (a == "--decay-stride" && i+1 < argc) decay_stride = atoi(argv[++i]);
        else if (a == "--sustain-stride" && i+1 < argc) sustain_stride = atoi(argv[++i]);
        else if (a == "--drum-rate" && i+1 < argc) drum_rate = atoi(argv[++i]);
        else if (a == "--no-drums") skip_drums = true;
        else if (a == "--loudness" && i+1 < argc) {
            std::string m = argv[++i];
            g_loudness = (m == "voice") ? LOUD_VOICE_RMS : LOUD_PROGRAM_K;
        }
        else if (a == "--no-peak-search") g_peak_search = false;
        else if (a == "--harm-max" && i+1 < argc) HARM_MAX = atoi(argv[++i]);
        else if (a == "--sr" && i+1 < argc) {
            SR = atoi(argv[++i]);
            NYQUIST = SR / 2.0;
            ANALYSIS_WIN = (SR == 22050) ? 8192 : (int)std::lround(8192.0 * SR / 22050.0);
        }
        else if (a == "--dense-programs" && i+1 < argc) {   // [DS port] e.g. 8-15,24-51
            std::string s = argv[++i] + std::string(","), tok;
            for (char c : s) {
                if (c != ',') { tok += c; continue; }
                if (tok.empty()) continue;
                size_t d = tok.find('-');
                int a0 = atoi(tok.c_str()), a1 = (d == std::string::npos) ? a0 : atoi(tok.c_str() + d + 1);
                for (int p = a0; p <= a1; ++p) dense_progs.push_back(p);
                tok.clear();
            }
        }
        else if (a == "--programs" && i+1 < argc) {
            std::string s = argv[++i], tok;
            for (char c : s) { if (c==',') { if(!tok.empty()){prog_filter.push_back(atoi(tok.c_str()));tok.clear();} } else tok+=c; }
            if (!tok.empty()) prog_filter.push_back(atoi(tok.c_str()));
        }
        else if (a[0] != '-') sf2 = a;
    }
    // [DS port] the original behaviour (--loudness voice) also measures exactly at h*f0
    if (g_loudness == LOUD_VOICE_RMS) g_peak_search = false;
    if (sf2.empty()) { fprintf(stderr, "usage: gm_extract <file.sf2> [--out DIR] [--programs 0,16,..] [--decay-stride N] [--sustain-stride N]\n"); return 1; }

    auto in_filter = [&](int p){ return prog_filter.empty() || std::find(prog_filter.begin(),prog_filter.end(),p)!=prog_filter.end(); };

    fs::create_directories(fs::path(out) / "voices");
    Renderer R(sf2);
    Builder VB;

    std::vector<double> hann(ANALYSIS_WIN);
    for (int n = 0; n < ANALYSIS_WIN; ++n) hann[n] = 0.5 - 0.5*std::cos(2.0*PI*n/ANALYSIS_WIN);

    // 0) silent placeholder (drums point here until ADPCM engine lands)
    VB.add("silent", 60, 1, false, 16, std::vector<int16_t>{0,0}, 50.0);

    // [DS port] loudness reference: piano C4 under the original per-voice normalization
    FILE* rep = fopen((fs::path(out)/"loudness_report.txt").string().c_str(), "w");
    const double f_ref = midi_to_hz(REF_NOTE);
    // [DS port] A / C apply to the piano family in program mode only (voice mode = original)
    AnalyzeOpt opt_piano;
    opt_piano.force_decay = opt_piano.inharm = (g_loudness == LOUD_PROGRAM_K);
    auto an_ref = analyze(R.render(0, REF_NOTE), f_ref, hann, opt_piano);
    const double target_k = k_level(an_ref.amps, f_ref) * SIGNAL_RMS_TARGET / an_ref.sig_rms;
    fprintf(rep, "loudness mode: %s\n", g_loudness == LOUD_PROGRAM_K ? "program (K-weighted, per-program gain)" : "voice (original: equal RMS per voice)");
    fprintf(rep, "target K-level (piano C4) = %.1f\n\n", target_k);
    fprintf(rep, "level = voice RMS relative to the original per-voice RMS 4200 [dB]\n\n");
    // Voice level (RMS at env = 1) = harmonic onset level (onset_rms) x program gain.
    // The program gain makes the program's C4 voice reach target_k in K-weighted level.
    auto program_gain = [&](const Analysis& a_c4) {
        // K-level of the C4 voice if its RMS were onset_rms: k_level(amps) * onset / sig_rms
        return target_k * a_c4.sig_rms / (k_level(a_c4.amps, f_ref) * a_c4.onset_rms);
    };
    auto make_voice = [&](const Analysis& an, double gain) {
        if (g_loudness == LOUD_VOICE_RMS) { g_capped = false; return normalize_int16(an.amps, an.sig_rms); }
        return scale_int16(an.amps, an.sig_rms, an.onset_rms * gain);
    };
    // [DS port] B: the late spectrum with exactly the same scale factor as make_voice
    auto make_late = [&](const Analysis& an, double gain) {
        double k = (g_loudness == LOUD_VOICE_RMS) ? SIGNAL_RMS_TARGET / an.sig_rms
                                                 : std::min(an.onset_rms * gain, VOICE_RMS_MAX) / an.sig_rms;
        std::vector<int16_t> out(an.late.size());
        for (size_t i = 0; i < an.late.size(); ++i) {
            long v = std::lround(an.late[i] * k);
            out[i] = (int16_t)std::max((long)0, std::min((long)HARM_CLIP, v));
        }
        out[0] = 0;
        return out;
    };
    auto level_db = [&](const Analysis& an, double gain) {
        if (g_loudness == LOUD_VOICE_RMS) return 0.0;
        double r = std::min(an.onset_rms * gain, VOICE_RMS_MAX);
        return 20.0 * std::log10(r / SIGNAL_RMS_TARGET);
    };

    // 1) piano family : per-note set shared by GM prog 0-7
    std::vector<int> piano_note_to_voice;
    printf("[piano] rendering A0..C8 per-note ...\n");
    const double g_piano = program_gain(an_ref);
    fprintf(rep, "[piano] gain %.4f\n", g_piano);
    // [DS port] C: B fitted note by note jumps around (e.g. 3e-5 .. 2e-4 between neighbours), so the
    //   stretch of the partials did not line up inside chords. Fit a smooth curve
    //   log10(B) = a + b*n + c*n^2 over the keyboard (weighted least squares on the reliable notes),
    //   then analyse every note again with the curve value.
    std::vector<std::vector<float>> piano_x(PIANO_HI - PIANO_LO + 1);
    std::vector<double> B_raw(PIANO_HI - PIANO_LO + 1, 0.0), B_smooth(PIANO_HI - PIANO_LO + 1, 0.0);
    for (int note = PIANO_LO; note <= PIANO_HI; ++note) {
        piano_x[note - PIANO_LO] = R.render(0, note);
        if (opt_piano.inharm)
            B_raw[note - PIANO_LO] = analyze(piano_x[note - PIANO_LO], midi_to_hz(note), hann, opt_piano).inharm_raw;
    }
    if (opt_piano.inharm) {
        // normal equations for y = a + b x + c x^2 (x = note - 60), notes 28..96 with B > 0
        double S[5] = {0}, T[3] = {0};
        for (int note = 28; note <= 96; ++note) {
            double B = B_raw[note - PIANO_LO];
            if (B <= 1e-6) continue;
            double xx = note - 60.0, y = std::log10(B), p = 1;
            for (int k = 0; k < 5; ++k) { S[k] += p; if (k < 3) T[k] += p * y; p *= xx; }
        }
        // solve [[S0 S1 S2][S1 S2 S3][S2 S3 S4]] [a b c] = T  (Cramer)
        auto det3 = [](double m[3][3]) {
            return m[0][0]*(m[1][1]*m[2][2]-m[1][2]*m[2][1]) - m[0][1]*(m[1][0]*m[2][2]-m[1][2]*m[2][0])
                 + m[0][2]*(m[1][0]*m[2][1]-m[1][1]*m[2][0]);
        };
        double M[3][3] = {{S[0],S[1],S[2]},{S[1],S[2],S[3]},{S[2],S[3],S[4]}};
        double D = det3(M), coef[3] = {0, 0, 0};
        if (std::fabs(D) > 1e-12) {
            for (int c = 0; c < 3; ++c) {
                double Mc[3][3];
                for (int r = 0; r < 3; ++r) for (int q = 0; q < 3; ++q) Mc[r][q] = (q == c) ? T[r] : M[r][q];
                coef[c] = det3(Mc) / D;
            }
        }
        fprintf(rep, "[piano] inharmonicity curve: log10(B) = %.4f %+.5f*(n-60) %+.6f*(n-60)^2\n", coef[0], coef[1], coef[2]);
        for (int note = PIANO_LO; note <= PIANO_HI; ++note) {
            double xx = note - 60.0;
            double B = std::pow(10.0, coef[0] + coef[1] * xx + coef[2] * xx * xx);
            B_smooth[note - PIANO_LO] = std::min(std::max(B, 1e-5), 0.02);
        }
    }
    for (int note = PIANO_LO; note <= PIANO_HI; ++note) {
        const auto& x = piano_x[note - PIANO_LO];
        AnalyzeOpt o = opt_piano;
        if (o.inharm) o.fixed_B = B_smooth[note - PIANO_LO];
        auto an = analyze(x, midi_to_hz(note), hann, o);
        auto hi = make_voice(an, g_piano);
        bool capped = g_capped;
        auto lo = make_late(an, g_piano);
        {   // [DS port diag] late/early ratio of a few partials (B) and energy above harmonic 64
            double e_all = 0, e_hi = 0;
            for (int h = 1; h <= an.nh; ++h) { double v = an.amps[h]*an.amps[h]; e_all += v; if (h > 64) e_hi += v; }
            auto r = [&](int h) { return (h <= an.nh && hi[h] > 0) ? (double)lo[h] / hi[h] : 0.0; };
            fprintf(rep, "  diag piano_%03d nh %3d  E>64 %4.1f%%  late/early h1 %.2f h4 %.2f h8 %.2f h16 %.2f\n",
                    note, an.nh, 100.0 * e_hi / (e_all + 1e-12), r(1), r(4), r(8), r(16));
        }
        fprintf(rep, "  piano_%03d  %+6.1f dB  tau %4.0f ms  %s  f1 %+5.1f cent  B %.2e (own %.2e)%s\n", note,
                level_db(an, g_piano), an.tau, an.sustained ? "sus" : "dec", g_last_f1_cents, an.inharm,
                B_raw[note - PIANO_LO], capped ? "  (capped)" : "");
        char nm[24]; snprintf(nm, sizeof(nm), "piano_%03d", note);
        int vi = VB.add(nm, note, an.nh, an.sustained, 0, hi, an.tau, &lo, an.inharm);
        piano_note_to_voice.push_back(vi);
    }
    printf("[piano] %d voices\n", (int)piano_note_to_voice.size());

    // 2) every other GM program (8..127)
    std::vector<int> gm_program_to_voice(128, piano_note_to_voice[60 - PIANO_LO]);
    std::vector<std::array<int,5>> multi;   // {prog, lo, hi, stride, base_voice}
    for (int prog = 8; prog < 128; ++prog) {
        if (!in_filter(prog)) continue;
        if (!R.has_preset(prog)) { gm_program_to_voice[prog] = 0; continue; }
        int cat = gm_category(prog);
        auto xp = R.render(prog, 60);
        auto ap = analyze(xp, midi_to_hz(60), hann);
        int stride = ap.sustained ? sustain_stride : decay_stride;
        // [DS port] selected programs (strings, harp, guitars, ...) are sampled per note like the piano
        if (std::find(dense_progs.begin(), dense_progs.end(), prog) != dense_progs.end()) stride = 1;
        int base = (int)VB.meta.size();
        int count = 0;
        const double g_prog = program_gain(ap);
        fprintf(rep, "[prog %3d] %-7s gain %.4f :", prog, CAT_NAMES[cat], g_prog);
        for (int n = NOTE_LO; n <= NOTE_HI; n += stride) {
            auto x = R.render(prog, n);
            auto an = analyze(x, midi_to_hz(n), hann);
            if (an.sustained) an.tau = release_tau_for_category(cat);
            auto hi = make_voice(an, g_prog);
            fprintf(rep, " %+.1f%s", level_db(an, g_prog), g_capped ? "*" : "");
            auto lo = make_late(an, g_prog);
            char nm[24]; snprintf(nm, sizeof(nm), "p%03d_%03d", prog, n);
            VB.add(nm, n, an.nh, an.sustained, cat, hi, an.tau, &lo, an.inharm);
            ++count;
        }
        fprintf(rep, "\n");
        multi.push_back({prog, NOTE_LO, NOTE_HI, stride, base});
        gm_program_to_voice[prog] = base;
        printf("[prog %3d] %-7s sustained=%d stride=%2d -> %d samples (base %d)\n",
               prog, CAT_NAMES[cat], (int)ap.sustained, stride, count, base);
    }

    // 3) drums -> silent placeholder for the iFFT voice path (real audio via ADPCM)
    std::vector<int> gm_drum_to_voice(128, 0);

    // 4) Drums: render at drum_rate, IMA-ADPCM 4-bit encode
    std::vector<uint8_t> drum_bytes;
    std::vector<DrumEntry> drum_map(128);
    int drum_count = 0;
    if (!skip_drums) {
        printf("\n[drums] rendering bank128 preset0 (Standard Kit) at %d Hz, IMA-ADPCM 4-bit ...\n", drum_rate);
        DrumRenderer DR(sf2, drum_rate);
        for (int note = DRUM_NOTE_LO; note <= DRUM_NOTE_HI; ++note) {
            auto wav = DR.render(note);
            auto pcm = trim_norm_pcm(wav, drum_rate);
            if (pcm.empty()) continue;
            auto enc = ima_adpcm_encode(pcm);
            drum_map[note].offset          = (uint32_t)drum_bytes.size();
            drum_map[note].length          = enc.num_samples;
            drum_map[note].init_predictor  = enc.init_predictor;
            drum_map[note].init_step_index = enc.init_step_index;
            drum_map[note].used            = 1;
            drum_bytes.insert(drum_bytes.end(), enc.bytes.begin(), enc.bytes.end());
            ++drum_count;
            printf("  note %3d: %5u smp (%4.0fms) -> %4zu B\n",
                   note, enc.num_samples,
                   (double)enc.num_samples*1000.0/drum_rate, enc.bytes.size());
        }
        printf("[drums] %d notes, %.1f KB ADPCM total\n",
               drum_count, drum_bytes.size()/1024.0);
    }

    fclose(rep);
    emit(out, VB, piano_note_to_voice, gm_program_to_voice, gm_drum_to_voice, multi,
         drum_rate, drum_bytes, drum_map);
    size_t total = VB.harm.size();
    printf("\nDONE: %d voices, %zu int16 (%.1f KB harmonic)",
           (int)VB.meta.size(), total, total*2/1024.0);
    if (!skip_drums)
        printf(" + %d drums (%.1f KB ADPCM @ %d Hz)",
               drum_count, drum_bytes.size()/1024.0, drum_rate);
    printf("\n");
    return 0;
}

// ---------------------------------------------------------------------------
static void emit(const std::string& out, const Builder& VB,
                 const std::vector<int>& piano_note_to_voice,
                 const std::vector<int>& gm_program_to_voice,
                 const std::vector<int>& gm_drum_to_voice,
                 const std::vector<std::array<int,5>>& multi,
                 int drum_rate,
                 const std::vector<uint8_t>& drum_bytes,
                 const std::vector<DrumEntry>& drum_map)
{
    // voices/voice_harm_data.h
    {
        FILE* f = fopen((fs::path(out)/"voices"/"voice_harm_data.h").string().c_str(), "w");
        fprintf(f,
            "// auto-generated: consolidated harmonic data (extern decl only)\n"
            "#pragma once\n#include <Arduino.h>\n\n"
            "extern const int16_t VOICE_HARM_DATA[];\n"
            "extern const uint32_t VOICE_HARM_TOTAL;\n");
        fclose(f);
    }
    // voices/voice_table.h  (MultiSample gains a 'stride' field)
    {
        FILE* f = fopen((fs::path(out)/"voices"/"voice_table.h").string().c_str(), "w");
        fprintf(f, "%s",
"// auto-generated voice_table.h\n"
"#pragma once\n"
"#include <Arduino.h>\n"
"#include \"voice_harm_data.h\"\n\n"
"#define VOICE_HARM_MAX 64\n\n"
"struct VoiceMeta {\n"
"    const char* name;\n"
"    float       base_hz;\n"
"    float       decay_tau_ms;\n"
"    uint8_t     nh;\n"
"    uint8_t     sustained;   // 1=hold(organ) 0=decay(piano)\n"
"    uint8_t     category;    // GM category 0..16\n"
"    float       peak;\n"
"    uint32_t    harm_off;\n"
"};\n\n"
"// stride = semitones between consecutive samples (1=per-note, 12=per-octave)\n"
"struct MultiSample { uint8_t program; uint8_t note_lo; uint8_t note_hi; uint8_t stride; uint16_t base_voice; };\n\n"
"extern const VoiceMeta voice_table[];\n"
"extern const int        VOICE_COUNT;\n"
"extern const uint16_t   piano_note_to_voice[88];\n"
"extern const uint16_t   gm_program_to_voice[128];\n"
"extern const uint16_t   gm_drum_to_voice[128];\n"
"extern const MultiSample multi_samples[];\n"
"extern const int        MULTI_SAMPLE_COUNT;\n\n"
"static inline const int16_t* voice_harm_ptr(uint16_t vi) {\n"
"    return &VOICE_HARM_DATA[voice_table[vi].harm_off];\n"
"}\n"
"static inline uint16_t voice_idx_from_drum(uint8_t note) { return gm_drum_to_voice[note & 0x7F]; }\n"
"static inline uint16_t voice_idx_from_note(uint8_t midi_note, uint8_t prog) {\n"
"    if (prog < 8 && midi_note >= 21 && midi_note <= 108)\n"
"        return piano_note_to_voice[midi_note - 21];\n"
"    for (int i=0;i<MULTI_SAMPLE_COUNT;i++) {\n"
"        const MultiSample& m = multi_samples[i];\n"
"        if (m.program==prog) {\n"
"            uint8_t n = midi_note;\n"
"            if (n < m.note_lo) n = m.note_lo;\n"
"            if (n > m.note_hi) n = m.note_hi;\n"
"            uint16_t idx = (uint16_t)(n - m.note_lo) / (m.stride ? m.stride : 1);\n"
"            return (uint16_t)(m.base_voice + idx);\n"
"        }\n"
"    }\n"
"    return gm_program_to_voice[prog];\n"
"}\n");
        fclose(f);
    }
    // voice_table.cpp
    {
        FILE* f = fopen((fs::path(out)/"voice_table.cpp").string().c_str(), "w");
        fprintf(f, "// auto-generated voice_table.cpp\n#include \"voices/voice_table.h\"\n\n");
        fprintf(f, "const int16_t VOICE_HARM_DATA[] = {\n");
        for (const auto& m : VB.meta) {
            fprintf(f, "  ");
            for (int k = 0; k <= m.nh; ++k) fprintf(f, "%d,", VB.harm[m.off + k]);
            fprintf(f, " // [%u] %s nh=%d\n", m.off, m.name.c_str(), m.nh);
        }
        fprintf(f, "};\n");
        fprintf(f, "const uint32_t VOICE_HARM_TOTAL = %zu;\n\n", VB.harm.size());

        fprintf(f, "const VoiceMeta voice_table[] = {\n");
        for (const auto& m : VB.meta)
            fprintf(f, "    {\"%s\", %.2ff, %.2ff, %d, %d, %d, 0.950f, %uu},\n",
                    m.name.c_str(), m.base_hz, m.tau, m.nh, m.sustained, m.cat, m.off);
        fprintf(f, "};\n");
        fprintf(f, "const int VOICE_COUNT = sizeof(voice_table)/sizeof(voice_table[0]);\n\n");

        fprintf(f, "const uint16_t piano_note_to_voice[88] = {\n  ");
        for (size_t i=0;i<piano_note_to_voice.size();++i) fprintf(f, "%d,", piano_note_to_voice[i]);
        fprintf(f, "\n};\n\n");

        fprintf(f, "const uint16_t gm_program_to_voice[128] = {\n  ");
        for (int v : gm_program_to_voice) fprintf(f, "%d,", v);
        fprintf(f, "\n};\n\n");

        fprintf(f, "const uint16_t gm_drum_to_voice[128] = {\n  ");
        for (int v : gm_drum_to_voice) fprintf(f, "%d,", v);
        fprintf(f, "\n};\n\n");

        fprintf(f, "const MultiSample multi_samples[] = {\n");
        for (const auto& m : multi)
            fprintf(f, "    {%d, %d, %d, %d, %d},\n", m[0], m[1], m[2], m[3], m[4]);
        fprintf(f, "};\n");
        fprintf(f, "const int MULTI_SAMPLE_COUNT = %d;\n", (int)multi.size());
        fclose(f);
    }

    // -------- [DS port] voices_harm.bin (NitroFS) -------------------------------
    //   The DS build keeps the harmonic data in the ROM file system and loads only the programs
    //   a song uses.  Layout: "IFVH", u32 version (1), u32 voice count, u32 harm total, then for
    //   every voice in order: harm[0..nh] then late[0..nh] (int16 LE).  Voice v starts at byte
    //   16 + 4 * harm_off(v).
    {
        FILE* f = fopen((fs::path(out)/"voices_harm.bin").string().c_str(), "wb");
        uint32_t hdr[4] = {0x48564649u /* "IFVH" */, 1u, (uint32_t)VB.meta.size(), (uint32_t)VB.harm.size()};
        fwrite(hdr, 4, 4, f);
        for (const auto& m : VB.meta) {
            fwrite(&VB.harm[m.off], 2, (size_t)m.nh + 1, f);
            fwrite(&VB.late[m.off], 2, (size_t)m.nh + 1, f);
        }
        fclose(f);
    }

    // -------- [DS port] voice_extra.cpp ---------------------------------------
    //   VOICE_HARM_LATE : same layout as VOICE_HARM_DATA, harmonics in the second window (B)
    //   VOICE_INHARM    : inharmonicity B per voice (C), 0 = exact harmonics
    //   VOICE_T_EARLY_MS / VOICE_T_LATE_MS : centres of the two analysis windows
    //   (kept in a separate file so that voice_table.cpp stays identical to the original tool)
    {
        FILE* f = fopen((fs::path(out)/"voice_extra.cpp").string().c_str(), "w");
        fprintf(f, "// auto-generated voice_extra.cpp ([DS port] late spectrum + inharmonicity)\n");
        fprintf(f, "#include <stdint.h>\n\n");
        fprintf(f, "const float VOICE_T_EARLY_MS = %.2ff;\n", t_early_ms());
        fprintf(f, "const float VOICE_T_LATE_MS  = %.2ff;\n\n", t_late_ms());
        fprintf(f, "const int16_t VOICE_HARM_LATE[] = {\n");
        for (const auto& m : VB.meta) {
            fprintf(f, "  ");
            for (int k = 0; k <= m.nh; ++k) fprintf(f, "%d,", VB.late[m.off + k]);
            fprintf(f, " // [%u] %s\n", m.off, m.name.c_str());
        }
        fprintf(f, "};\n\n");
        fprintf(f, "const float VOICE_INHARM[] = {\n");
        for (size_t i = 0; i < VB.meta.size(); ++i)
            fprintf(f, "  %.4ef, // %s\n", VB.inharm[i], VB.meta[i].name.c_str());
        fprintf(f, "};\n");
        fclose(f);
    }

    // -------- drum_data.h (header) ------------------------------------------
    {
        FILE* f = fopen((fs::path(out)/"voices"/"drum_data.h").string().c_str(), "w");
        fprintf(f, "%s",
"// auto-generated drum_data.h - IMA-ADPCM 4-bit mono drum samples\n"
"#pragma once\n#include <Arduino.h>\n\n");
        fprintf(f, "#define DRUM_SAMPLE_RATE %d\n\n", drum_rate);
        fprintf(f, "%s",
"struct DrumSample {\n"
"    uint32_t offset;     // byte offset into DRUM_ADPCM_DATA\n"
"    uint32_t length;     // number of decoded samples (nibbles)\n"
"    int16_t  init_predictor;\n"
"    uint8_t  init_step_index;\n"
"    uint8_t  used;       // 0 = no sample mapped for this MIDI note\n"
"};\n\n"
"extern const uint8_t      DRUM_ADPCM_DATA[];\n"
"extern const uint32_t     DRUM_ADPCM_TOTAL_BYTES;\n"
"extern const DrumSample   drum_map[128];\n");
        fclose(f);
    }
    // -------- drum_data.cpp (data) ------------------------------------------
    {
        FILE* f = fopen((fs::path(out)/"drum_data.cpp").string().c_str(), "w");
        fprintf(f, "// auto-generated drum_data.cpp\n#include \"voices/drum_data.h\"\n\n");
        fprintf(f, "const uint8_t DRUM_ADPCM_DATA[%zu] = {", drum_bytes.empty() ? 1 : drum_bytes.size());
        if (drum_bytes.empty()) {
            fprintf(f, "0x00");   // valid 1-byte placeholder when --no-drums
        } else {
            for (size_t i = 0; i < drum_bytes.size(); ++i) {
                if ((i & 15) == 0) fprintf(f, "\n  ");
                fprintf(f, "0x%02X,", drum_bytes[i]);
            }
        }
        fprintf(f, "\n};\n");
        fprintf(f, "const uint32_t DRUM_ADPCM_TOTAL_BYTES = %zu;\n\n", drum_bytes.size());
        fprintf(f, "const DrumSample drum_map[128] = {\n");
        for (int i = 0; i < 128; ++i) {
            const auto& m = drum_map[i];
            fprintf(f, "  {%uu, %uu, %d, %u, %u},%s\n",
                    m.offset, m.length, m.init_predictor, m.init_step_index, m.used,
                    m.used ? "" : "   // (unused)");
        }
        fprintf(f, "};\n");
        fclose(f);
    }
}
