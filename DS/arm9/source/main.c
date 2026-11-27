// iFFT MIDI DS - ARM9 メイン
//
// ・MIDI モード (既定): SD カードのルート直下と /midi/ (と nitro:/midi/) にある曲を順に再生 (最後まで行くと先頭へ)
// ・DEMO モード: テストフレーズ (アルペジオ + ベース、同時発音数テスト付き)
// どちらも iFFT 合成 (synth) → 音声ストリーム (stream) → サウンドチャンネル。
//
// 画面: 上 = ノーツ表示 (notes_view)、下 = 曲情報 (infoscreen) / SELECT でデバッグ表示
//
// 操作 (MIDI): A 再生/停止  ← → 前/次の曲  L DEMO へ  SELECT デバッグ表示  B 最大負荷リセット  START 終了
// 操作 (DEMO): A 開始/停止  Y / R 音色  X 和音を重ねる  L MIDI へ  SELECT デバッグ表示
#include <nds.h>
#include <malloc.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>

#include "cover.h"
#include "version.h"
#include "demo.h"
#include "drum.h"
#include "infoscreen.h"
#include "notes_view.h"
#include "screens.h"
#include "ifft_fast.h"
#include "ifft_q15.h"
#include "player.h"
#include "stream.h"
#include "synth.h"
#include "voices/voice_table.h"
#include "voice_bank.h"

#define BENCH_RUNS 4

static int32_t work_re[FFT_N];
static int32_t work_im[FFT_N];
static int32_t in_re[FFT_N];
static int32_t in_im[FFT_N];

// ---------------------------------------------------------------- iFFT ベンチマーク (起動時 1 回)
static void run_fft_bench(void)
{
    u32 s = 12345;
    for (int i = 0; i < FFT_N; i++)
    {
        s = s * 1664525u + 1013904223u;
        in_re[i] = (int32_t)(s >> 15) - 65536;
        s = s * 1664525u + 1013904223u;
        in_im[i] = (int32_t)(s >> 15) - 65536;
    }
    u32 c_fast = 0;
    for (int r = 0; r < BENCH_RUNS; r++)
    {
        memcpy(work_re, in_re, sizeof(work_re));
        memcpy(work_im, in_im, sizeof(work_im));
        ifft_q15(work_re, work_im);

        memcpy(fft_re, in_re, sizeof(fft_re));
        memcpy(fft_im, in_im, sizeof(fft_im));
        cpuStartTiming(0);
        ifft_fast();
        c_fast += cpuEndTiming();
    }
    int bad = 0;
    for (int i = 0; i < FFT_N; i++)
        bad += (work_re[i] != fft_re[i]) + (work_im[i] != fft_im[i]);
    printf("iFFT %6luc %s\n", (unsigned long)(c_fast / BENCH_RUNS * 2),
           bad == 0 ? "BIT-EXACT" : "MISMATCH!");
}

// ---------------------------------------------------------------- モード
enum { MODE_MIDI, MODE_DEMO };
static int mode = MODE_MIDI;
static bool running = true;     // MIDI: 再生中 / DEMO: 演奏中
static int song_sel = 0;

static u32 event_cyc_max, paint_cyc_max, ifft_cyc_max, wait_cyc_max, post_cyc_max;
static u32 draw_cyc;   // 上画面の更新 (1 フレーム分) にかかった ARM9 サイクル

static void reset_max(void)
{
    stream_reset_max();
    drum_reset_max();
    synth_reset_levels();
    event_cyc_max = paint_cyc_max = ifft_cyc_max = wait_cyc_max = post_cyc_max = 0;
}

// stream から 1 ホップごとに呼ばれる
static void render_hop(int16_t *out_l, int16_t *out_r, u32 hop)
{
    cpuStartTiming(0);
    if (running)
    {
        if (mode == MODE_MIDI)
            player_tick(hop);
        else
            demo_tick(hop);
    }
    u32 ev = cpuEndTiming() * 2;
    if (ev > event_cyc_max)
        event_cyc_max = ev;

    // 合成。ドラムは 1 つ前のホップで ARM7 に頼んでおいた結果を、iFFT の後に受け取って足す
#ifdef START_SINE_SKIP
    (void)0;   // 調査用: 合成しない (負荷ほぼ 0)
#else
    synth_render(out_l, out_r, hop);
#endif
#if defined(START_SINE) || defined(START_SINE_SKIP)
    // 調査用: 出力を 1000Hz の正弦波 (左右同じ、位相連続) に差し替える。エミュレーターの音飛びを見つけるため
    {
        static uint32_t ph;
        const uint32_t dph = (uint32_t)(1000.0 * 4294967296.0 / 32728.5);
        for (int i = 0; i < 1024; i++)
        {
            int16_t v = (int16_t)(sinLerp((int16_t)(ph >> 17)) >> 1);   // sinLerp: 1 周 = 32768, 振幅 4096 → 2048
            out_l[i] = out_r[i] = (int16_t)(v * 4);
            ph += dph;
        }
    }
#endif
    // 次のホップのドラムを ARM7 に頼む (player / demo が先読みで集めたノートオン)。
    // ARM7 は次のホップの合成までの丸 1 ホップを使える
    drum_begin_hop(hop + 1);

    u32 pc, ic, wc, oc;
    synth_last_profile(&pc, &ic, &wc, &oc);
    if (pc > paint_cyc_max) paint_cyc_max = pc;
    if (ic > ifft_cyc_max)  ifft_cyc_max = ic;
    if (wc > wait_cyc_max)  wait_cyc_max = wc;
    if (oc > post_cyc_max)  post_cyc_max = oc;
}

// 曲の読み込み (その間は合成できないので無音にする)

static bool sw_log_shown;   // START_SWITCH_TEST の結果を表示中 (デバッグ表示で上書きしない)

static void load_song(int index)
{
    int n = player_song_count();
    if (n == 0)
        return;
    song_sel = (index % n + n) % n;
    // 前の曲のカバー画像は、曲を読む前に捨てる (大きい MIDI を読むメモリを空ける)
    infoscreen_set_cover(NULL);
    cover_free();
    infoscreen_show_song(song_sel, n);   // 読み込み中も曲名が見えるよう先に描く
    stream_mute_begin();
    bool ok = player_load(song_sel);
    // 曲と同じ名前の JPEG があれば展開を始める (見出しだけ読む。展開は再生しながら少しずつ。cover_step)
    if (ok)
        cover_begin(player_song(song_sel)->path);
    stream_mute_end();
    running = ok;
    reset_max();   // 読み込み直後の山は測定から外す
}

static void enter_demo(void)
{
    synth_all_off();
    player_stop();
    // DEMO で使う楽器の音色を読む (ROM のファイルから。読む間は音を止める)
    stream_mute_begin();
    {
        uint8_t used[128] = {0};
        demo_voice_mask(used);
        voice_bank_load(used);
    }
    stream_mute_end();
    mode = MODE_DEMO;
    demo_reset();
    running = true;
    reset_max();
    infoscreen_show_demo(demo_program_name(), demo_program() + 1);
}

// ---------------------------------------------------------------- 画面表示
static void print_time(u32 ms)
{
    printf("%2lu:%02lu", (unsigned long)(ms / 60000), (unsigned long)(ms / 1000 % 60));
}

// 下画面: 曲情報の進行バーと最下行の状態 (常時)
static void update_info(void)
{
    stream_stats_t st;
    stream_get_stats(&st);
    drum_status_t ds;
    drum_get_status(&ds);

    if (mode == MODE_MIDI)
    {
        player_status_t ps;
        player_get_status(st.hops_played, &ps);
        infoscreen_update_progress(ps.pos_ms, ps.len_ms, running);
    }

    u32 load = (u32)((u64)st.last_cycles * 100 / st.hop_cycles);
    u32 maxl = (u32)((u64)st.max_cycles * 100 / st.hop_cycles);
    char line[64];
    if (st.underruns)
        snprintf(line, sizeof(line), "CPU %lu%% max %lu%%  Underrun %lu", (unsigned long)load,
                 (unsigned long)maxl, (unsigned long)st.underruns);
    else
    {
        // 聞き比べ用の切り替えの状態 (Y: 時間変化 T、X: 非調和性 I。大文字 = 有効)
        bool fl, fi;
        synth_get_features(&fl, &fi);
        // T = 時間で変わる音色 (Y)、I = 非調和性 (X)、P = 正確な位置 (R)、S = 打ち直し (↓)。+ 有効、- 無効
        // F = 位相を共通の時計で (↑)、G = 自動音量 (タッチ上半分)、N = 誤差の繰り越し (タッチ下半分)
        // V = 鳴っている音の数、W = 時間差によるステレオ (1 行 30 文字に収めるため CPU の後の空白は省く)
        snprintf(line, sizeof(line), "CPU%lu/%lu%% V%d T%cI%cP%cS%cF%cG%cN%cW%c", (unsigned long)load,
                 (unsigned long)maxl, synth_active_notes(), fl ? '+' : '-', fi ? '+' : '-',
                 synth_exact_placement() ? (synth_exact_placement_degraded() ? '~' : '+') : '-',
                 synth_restrike() ? '+' : '-', synth_phase_lock() ? '+' : '-', synth_agc() ? '+' : '-',
                 synth_noise_shaping() ? '+' : '-', synth_stereo_itd() ? '+' : '-');
    }
    infoscreen_update_status(line);
}

// 下画面: デバッグ表示 (SELECT で切り替え。表示中だけ書く)
static void print_debug(void)
{
    stream_stats_t st;
    stream_get_stats(&st);
    u32 pc, ic, wc, oc;
    synth_last_profile(&pc, &ic, &wc, &oc);
    drum_status_t ds;
    drum_get_status(&ds);

    // \x1b[行;列H でカーソル移動、\x1b[2K で行を消す。各行は 32 文字以内
    printf("\x1b[4;0H");
    if (mode == MODE_MIDI)
    {
        player_status_t ps;
        player_get_status(st.hops_played, &ps);
        printf("\x1b[2KMIDI %d/%d  %s\n", song_sel + 1, player_song_count(),
               running ? "PLAY" : "STOP");
        printf("\x1b[2K %.31s\n", player_song_name(song_sel));
        printf("\x1b[2K ");
        print_time(ps.pos_ms);
        printf(" / ");
        print_time(ps.len_ms);
        printf(" trk%u %lums\n", ps.tracks, (unsigned long)ps.load_ms);   // トラック数と読み込みにかかった時間
        if (player_error()[0])
            printf("\x1b[2K ERR: %.26s\n", player_error());
        else
            printf("\x1b[2K notes %lu drums %lu\n", (unsigned long)ps.note_ons,
                   (unsigned long)ps.drum_ons);
    }
    else
    {
        uint16_t vi = voice_idx_from_note(60, demo_program());
        printf("\x1b[2KDEMO  %s\n", running ? "PLAY" : "STOP");
        printf("\x1b[2K Prog %3d %.21s\n", demo_program() + 1, demo_program_name());
        printf("\x1b[2K C4 v%4u %-14.14s nh%2u\n", vi, voice_table[vi].name, voice_table[vi].nh);
        printf("\x1b[2K pad layers %d\n", demo_pad_layers());
    }

    u32 load10 = (u32)((u64)st.last_cycles * 1000 / st.hop_cycles);
    u32 max10  = (u32)((u64)st.max_cycles * 1000 / st.hop_cycles);

    // 音量: ソフトクリップ前のピーク (32767 で最大) と、ソフトクリップ (24000 超) にかかった割合
    int32_t lv, lvmax;
    uint32_t clip;
    synth_get_levels(&lv, &lvmax, &clip);
    int32_t pl, pr;
    synth_get_side_peaks(&pl, &pr);
    printf("\x1b[8;0H\x1b[2KL%5ld R%5ld max%5ld clip%lu.%lu%%\n", (long)pl, (long)pr, (long)lvmax,
           (unsigned long)(clip / 10), (unsigned long)(clip % 10));
    (void)lv;

    printf("\x1b[9;0H");
    // 自動音量の倍率 (x1.00 = そのまま)
    const int32_t ag = synth_agc_gain();
    // ヒープの空き (確保済みの領域の中の空き。KB)
    struct mallinfo mi = mallinfo();
    printf("\x1b[2Khops %6lu un %lu AGC%ld.%02ld f%luK\n", (unsigned long)st.hops_played, (unsigned long)st.underruns,
           (long)(ag / 4096), (long)((ag % 4096) * 100 / 4096), (unsigned long)(mi.fordblks / 1024));
    printf("\x1b[2Knotes %3d harm %4d bank %3luK\n", synth_active_notes(), synth_active_harmonics(),
           (unsigned long)(voice_bank_bytes() / 1024));
    // ARM7 の負荷 = ミックスのサイクル / 1 ホップ (1024 サンプル × 1 サンプルのバスクロック数)
    if (ds.ok)
        printf("\x1b[2Kdrum %2lu/%2luv ARM7 %2lu%% max %3lu%%\n", (unsigned long)ds.active_voices,
               (unsigned long)ds.voices_max,
               (unsigned long)(ds.arm7_cycles * 100 / (STREAM_HOP * STREAM_SND_TIMER * 2u)),
               (unsigned long)(ds.arm7_cycles_max * 100 / (STREAM_HOP * STREAM_SND_TIMER * 2u)));
    else
        printf("\x1b[2Kdrum: ARM7 no reply (off)\n");
    printf("(ARM9 cyc/hop)   now     max\n");
    // st = 同時発音の枠の置き換え / そのうち押されている音を止めた / 鳴る前に消えた
    uint32_t steals, held, lost;
    synth_steal_stats(&steals, &held, &lost);
    printf("\x1b[2K ev st%lu/%lu/%lu\x1b[13;23H%8lu\n", (unsigned long)steals, (unsigned long)held, (unsigned long)lost,
           (unsigned long)event_cyc_max);
    printf(" paint  %8lu %8lu\n", (unsigned long)pc, (unsigned long)paint_cyc_max);
    printf(" ifft   %8lu %8lu\n", (unsigned long)ic, (unsigned long)ifft_cyc_max);
    printf(" dwait  %8lu %8lu\n", (unsigned long)wc, (unsigned long)wait_cyc_max);
    printf(" window %8lu %8lu\n", (unsigned long)oc, (unsigned long)post_cyc_max);
    printf(" total  %8lu %3lu.%lu%%  \n", (unsigned long)st.last_cycles,
           (unsigned long)(load10 / 10), (unsigned long)(load10 % 10));
    printf(" max    %8lu %3lu.%lu%%  \n", (unsigned long)st.max_cycles,
           (unsigned long)(max10 / 10), (unsigned long)(max10 % 10));
    printf(" draw   %8lu (notes view)\n", (unsigned long)draw_cyc);

    printf("\x1b[20;0H\x1b[2Kcover %.25s\n", mode == MODE_MIDI ? cover_status() : "-");
    printf("\x1b[21;0H\x1b[2K");
    if (mode == MODE_MIDI)
        printf("A:play </> song Y/X/R/v/^\n");
    else
        printf("A:on Y/R:voice X:pad L:midi\n");
    printf("\x1b[2KSELECT:info  B:reset max");
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    screens_init();      // 上: ノーツ表示 / 下: 曲情報 + デバッグ用コンソール
    infoscreen_init();
    notes_view_init();
    printf("iFFT MIDI DS v%s\n", IFFTMIDI_VERSION);

    player_init();
    printf("%s\n", player_storage_info());

    fft_q15_init();
    synth_init();      // ifft_fast_init() もここで呼ばれる (ベンチより先に必要)
    voice_bank_init(); // 曲ごとに読む音色の表 (起動時に確保して、曲の読み込みでメモリが断片化しないように)
    run_fft_bench();

    // ARM7 のドラムミキサーと接続し、合成の窓掛け段で結果を足すようにする
    bool drum_ok = drum_init();
    synth_set_mix_source(drum_finish_hop);
    printf("ARM7 drum mixer: %s\n", drum_ok ? "OK" : "NO REPLY");

#ifdef MIDI_SELFTEST
    // 全曲を読み込んで結果を表示するだけのテスト (build 時に -DMIDI_SELFTEST)
    screens_set_debug(true);
    for (int i = 0; i < player_song_count(); i++)
    {
        bool ok = player_load(i);
        player_status_t ps;
        player_get_status(0, &ps);
        printf("%-12.12s ", player_song_name(i));
        if (ok)
        {
            print_time(ps.len_ms);
            printf(" %5lu %4lums\n", (unsigned long)ps.note_ons, (unsigned long)ps.load_ms);
            printf("   vol %4lu ped %4lu bend %5lu\n", (unsigned long)ps.cc_volume,
                   (unsigned long)ps.cc_sustain, (unsigned long)ps.bends);
        }
        else
            printf("ERR %.14s\n", player_error());
    }
    player_stop();
    while (1)
        swiWaitForVBlank();
#endif

#ifdef START_DEBUG
    screens_set_debug(true);
#endif
#ifdef START_NO_AGC
    synth_set_agc(false);
#endif
#ifdef START_NO_NS
    synth_set_noise_shaping(false);
#endif
#ifdef START_NO_ITD
    synth_set_stereo_itd(false);
#endif
#ifdef START_PHASE_RANDOM
    synth_set_phase_lock(false);
#endif
    stream_start(render_hop);
#ifndef START_SONG
#define START_SONG 0
#endif
#ifdef START_DEMO
    if (1)
#else
    if (player_song_count() == 0)
#endif
        enter_demo();
    else
        load_song(START_SONG);

#ifdef START_STRESS
    // 調査用: 負荷試験。曲は止めて、ピアノで START_STRESS 音を同時に鳴らし続ける (2 秒ごとに打ち直す)
    player_stop();
    static bool stress_on = true;
#ifndef STRESS_PROG
#define STRESS_PROG 0
#endif
    {
        uint8_t used[128] = {0};
        used[STRESS_PROG] = 1;
        synth_all_off();
        stream_mute_begin();
        voice_bank_load(used);
        stream_mute_end();
    }
#endif
#ifdef START_CAPTURE
    // 調査用: 曲の頭から START_CAPTURE 秒を録音して SD の capture.wav に保存する
    bool cap_saved = false;
    printf(stream_capture_start(START_CAPTURE) ? "capture: recording\n" : "capture: no memory\n");
#endif

    u32 frame = 0;
    while (1)
    {
        stream_update();
#ifdef START_CAPTURE
        if (!cap_saved && stream_capture_done())
        {
            bool ok = stream_capture_save("fat:/capture.wav");
            printf("\x1b[20;0Hcapture: %s\n", ok ? "SAVED" : "SAVE FAILED");
            cap_saved = true;
        }
#endif
        swiWaitForVBlank();
#ifdef START_STRESS
        {
            static u32 st_frame;
            if (stress_on && st_frame++ % 120 == 0)
            {
                stream_stats_t sst;
                stream_get_stats(&sst);
                for (int i = 0; i < START_STRESS; i++)
                {
                    const uint8_t note = (uint8_t)(21 + (i % 88));
                    synth_note_on(note, 100, voice_idx_from_note(note, STRESS_PROG), (uint8_t)(i / 88), sst.hops_played + 1000);
                }
            }
        }
#endif
#ifdef START_SWITCH_TEST
        // 調査用: 曲を自動で切り替える (START_SONG → 1 → START_SONG → 2 → START_SONG ...)、4 秒ごと。
        // 8 回切り替えたら結果を表示する (OK/NG、ヒープの終わり、確保済みの大きさ a、その中の空き f。KB)
        {
            static u32 sw_frame, sw_step;
            if (++sw_frame % 240 == 0 && sw_step < 8)
            {
                sw_step++;
                load_song((sw_step & 1) ? (int)(sw_step / 2 + 1) : START_SONG);
                static char sw_log[8][64];
                {
                    struct mallinfo mi = mallinfo();
                    void *p = malloc(64 * 1024);
                    snprintf(sw_log[sw_step - 1], 64, "%lu s%d %s %lx a%lu f%lu %lx", (unsigned long)sw_step, song_sel,
                             running ? "OK" : "NG", (unsigned long)sbrk(0), (unsigned long)(mi.arena / 1024),
                             (unsigned long)(mi.fordblks / 1024), (unsigned long)p);
                    free(p);
                }
                if (sw_step == 8)
                {
                    sw_log_shown = true;
                    printf("\x1b[2J");
                    for (int i = 0; i < 8; i++)
                        printf("%.31s\n", sw_log[i]);
                }
            }
        }
#endif

        // 上画面のノーツ表示 (VBlank の直後に。スクロール量と鍵盤の更新が画面の途中で変わらないように)
        cpuStartTiming(0);
        notes_view_update(mode == MODE_MIDI);
        draw_cyc = cpuEndTiming() * 2;

        // 曲を SD から読み足す (合成している位置の 2 秒先まで。ノーツ表示もこれを読む)。
        // SD の読み込みは時間がかかることがあるので、必ずノーツ表示の後に (前に置いていたとき、スクロール位置の
        // 書き換えが画面の描画中にずれ込み、ノーツの画面がちらついていた)
        if (mode == MODE_MIDI)
            player_pump();

        scanKeys();
        u16 down = keysDown();

        if (down & KEY_SELECT)
            screens_set_debug(!screens_debug());

        if (down & KEY_L)
        {
            if (mode == MODE_MIDI)
                enter_demo();
            else if (player_song_count() > 0)
            {
                synth_all_off();
                mode = MODE_MIDI;
                load_song(song_sel);
            }
        }
        else if (mode == MODE_MIDI)
        {
            if (down & KEY_A)
            {
                if (running)
                {
                    player_stop();
                    running = false;
                }
                else
                    load_song(song_sel);
            }
            // 聞き比べ: Y = 時間で変わる音色、X = ピアノの非調和性 の切り替え
            if (down & (KEY_Y | KEY_X))
            {
                bool fl, fi;
                synth_get_features(&fl, &fi);
                if (down & KEY_Y) fl = !fl;
                if (down & KEY_X) fi = !fi;
                synth_set_features(fl, fi);
            }
            // R = 倍音を正確な位置に置く / 元の一番近い bin に置く
            if (down & KEY_R)
                synth_set_exact_placement(!synth_exact_placement());
            // ↓ = 同じ音の打ち直しを新しい打鍵にする / 元の再トリガー
            if (down & KEY_DOWN)
                synth_set_restrike(!synth_restrike());
            // ↑ = 倍音の位相を共通の時計で決める / 打鍵ごとにランダム
            if (down & KEY_UP)
                synth_set_phase_lock(!synth_phase_lock());
            // 下画面をタッチ
            //   曲情報 / カバー画像の画面: シークバー = その位置から再生、それより上 = カバー画像 ⇔ 曲情報
            //   デバッグ表示 (SELECT): 上・中・下の 1/3 = 自動音量 / 誤差の繰り越し (11 ビット相当) / 時間差によるステレオ の オン / オフ
            if (down & KEY_TOUCH)
            {
                touchPosition tp;
                touchRead(&tp);
                if (screens_debug())
                {
                    // 上から 1/3 ずつ: 自動音量 / 誤差の繰り越し / 時間差によるステレオ
                    if (tp.py < 64)
                        synth_set_agc(!synth_agc());
                    else if (tp.py < 128)
                        synth_set_noise_shaping(!synth_noise_shaping());
                    else
                        synth_set_stereo_itd(!synth_stereo_itd());
                }
                else
                {
                    uint32_t pm;
                    int hit = infoscreen_hit(tp.px, tp.py, &pm);
                    if (hit == INFO_HIT_SEEK)
                    {
                        // 飛び先まで曲を頭から読み進めるので、その間は無音にする (大きな曲は時間がかかる)
                        uint32_t len = player_length_ms();
                        stream_mute_begin();
                        bool ok = player_seek((uint32_t)((uint64_t)len * pm / 1000));
                        stream_mute_end();
                        if (ok)
                            running = true;
                    }
                    else if (hit == INFO_HIT_PICTURE)
                        infoscreen_toggle_view();
                }
            }
            if (down & KEY_RIGHT)
                load_song(song_sel + 1);
            if (down & KEY_LEFT)
                load_song(song_sel - 1);

            // 曲が終わったら次の曲へ (元の CFG_REPEAT_MODE と同じく最後の次は先頭)
            stream_stats_t st;
            stream_get_stats(&st);
            if (running && player_is_finished(st.hops_played))
                load_song(song_sel + 1);
        }
        else
        {
            if (down & KEY_A)
            {
                running = !running;
                if (!running)
                {
                    synth_all_off();
                    drum_reset();
                }
                demo_reset();
            }
            if (down & (KEY_Y | KEY_R))
            {
                demo_next_program((down & KEY_Y) ? +1 : -1);
                infoscreen_show_demo(demo_program_name(), demo_program() + 1);
            }
            if (down & KEY_X)
                demo_more_pad();
        }

        if (down & KEY_B)
            reset_max();
        if (down & KEY_START)
            break;

#ifdef START_SEEK_PCT
        // 調査用: 起動から 5 秒後に、曲の START_SEEK_PCT % の位置へシークする (シークバーのタップと同じ処理)
        if (frame == 300 && mode == MODE_MIDI)
        {
            stream_mute_begin();
            if (player_seek((uint32_t)((uint64_t)player_length_ms() * START_SEEK_PCT / 100)))
                running = true;
            stream_mute_end();
        }
#endif
        // カバー画像を少しずつ展開し、できたら下画面に出す
        if (cover_step() && mode == MODE_MIDI)
        {
            infoscreen_set_cover(cover_pixels());
            infoscreen_show_song(song_sel, player_song_count());
        }

        if ((++frame % 15) == 0)
        {
            update_info();
            if (screens_debug())
                if (!sw_log_shown)
                    print_debug();
        }
    }

    stream_stop();
    return 0;
}
