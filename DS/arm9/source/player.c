// player.c - 説明は player.h を参照
#include <nds.h>
#include <dirent.h>
#include <fat.h>
#include <filesystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "drum.h"
#include "midi.h"
#include "player.h"
#include "stream.h"
#include "synth.h"
#include "voices/voice_table.h"
#include "voice_bank.h"

#define DRUM_CH          9
#define NOTE_MAX_HOPS    ((30000 * STREAM_RATE / 1000 + STREAM_HOP - 1) / STREAM_HOP) // 30 秒
#define TAIL_HOPS        ((2000 * STREAM_RATE / 1000) / STREAM_HOP)                   // 2 秒


static player_song_t songs[PLAYER_MAX_SONGS];
static int   song_count;
static char  storage_info[48] = "";
static int   songlist_entries;   // SongList.txt で見つかった曲の数

// 曲は SD から少しずつ読む (midi.c のリング = 「ビン」)。ev_pos / drum_pos はリングの通し番号
static midi_info_t info;
static bool     loaded;
static bool     playing;
static int      cur_index = -1;
static uint32_t start_hop;
static bool     start_pending;
static uint32_t ev_pos;
static uint32_t drum_pos;   // ドラムの先読み用の位置 (ev_pos より最大 1 ホップ先)
static uint32_t render_until;   // 最後に合成したホップの終わり (曲内のサンプル位置)
#define READ_AHEAD_SMP (2 * STREAM_RATE)   // リングに先に入れておく長さ (ノーツ表示の 1.5 秒先 + 余裕)

// ノーツ表示との受け渡し: 曲を読んだ・シークしたら serial を変え、表示は view_start から読み直す。
// シークした時点で押されている音 (held) は、表示がその続きを描くのに使う
static uint32_t song_serial;
static uint32_t view_start;
#define MAX_HELD 512
static midi_held_t held[MAX_HELD];
static int      held_n;
static uint8_t  ch_prog[16];
static bool     seek_pending;   // 次に合成されるホップを曲の seek_hop 番目のホップにする
static uint32_t seek_hop;

// ---- チャンネルごとのコントローラ (DS 版で追加。元は CC・ピッチベンドを使わない) ----
typedef struct
{
    uint8_t volume;       // CC7  (既定 100)
    uint8_t expression;   // CC11 (既定 127)
    uint8_t sustain;      // CC64 (64 以上で踏んでいる)
    uint8_t pan;          // CC10 (0 = 左、64 = 中央、127 = 右)
    uint8_t rpn_msb, rpn_lsb;   // CC101 / CC100 (127 = 未選択)
    int32_t bend;         // -8192〜8191
    int32_t bend_range;   // セント (RPN 0。既定 200 = ±2 半音)
} chan_state_t;
static chan_state_t ch_state[16];

// 音量の曲線は GM の推奨と同じ 2 乗 (40·log10)。
// ただし元は CC7 を無視していた (= 常に 1.0) ので、多くの曲が使う「CC7 = 100、CC11 = 127」を 1.0 にして、
// 今までの音量が変わらないようにする (それより大きい値は最大 (127/100)^2 = 1.61 倍)。
static int32_t channel_gain(uint8_t ch)
{
    uint32_t ve = (uint32_t)ch_state[ch].volume * ch_state[ch].expression;   // 最大 16129
    const uint32_t ref = 100u * 127u;                                       // 12700 で 1.0
    return (int32_t)(((uint64_t)ve * ve * 32768u) / ((uint64_t)ref * ref));
}

static void apply_channel(uint8_t ch)
{
    synth_set_channel_gain(ch, channel_gain(ch));
}

// コントローラを初期値に戻す (CC121 と同じ範囲 + 音量)
static void reset_channel(uint8_t ch, bool volume_too)
{
    chan_state_t *s = &ch_state[ch];
    if (volume_too)
        s->volume = 100;
    s->expression = 127;
    s->sustain = 0;
    s->rpn_msb = s->rpn_lsb = 127;
    s->bend = 0;
    if (volume_too)
    {
        s->bend_range = 200;
        s->pan = 64;
        synth_set_pan(ch, 64);
        if (ch == DRUM_CH)
            synth_set_mix_pan(64);
    }
    apply_channel(ch);
    synth_set_sustain(ch, false);
    synth_set_pitch_bend(ch, 0);
}

static void reset_channels(void)
{
    synth_reset_channels();
    for (uint8_t ch = 0; ch < 16; ch++)
        reset_channel(ch, true);
}

static void control_change(uint8_t ch, uint8_t cc, uint8_t val)
{
    chan_state_t *s = &ch_state[ch];
    switch (cc)
    {
        case 7:     // Volume
            s->volume = val;
            apply_channel(ch);
            break;
        case 11:    // Expression
            s->expression = val;
            apply_channel(ch);
            break;
        case 10:    // Pan (ステレオ。ドラムのチャンネルはドラム全体のパン)
            s->pan = val;
            if (ch == DRUM_CH)
                synth_set_mix_pan(val);
            else
                synth_set_pan(ch, val);
            break;
        case 64:    // Sustain (ダンパーペダル)
        {
            bool on = val >= 64;
            if (on != (s->sustain >= 64))
                synth_set_sustain(ch, on);
            s->sustain = val;
            break;
        }
        case 101: s->rpn_msb = val; break;
        case 100: s->rpn_lsb = val; break;
        case 6:     // Data Entry MSB: RPN 0 = ピッチベンド幅 (半音)
            if (s->rpn_msb == 0 && s->rpn_lsb == 0)
            {
                s->bend_range = val * 100 + (s->bend_range % 100);
                synth_set_pitch_bend(ch, s->bend * s->bend_range / 8192);
            }
            break;
        case 38:    // Data Entry LSB: RPN 0 = ピッチベンド幅 (セント)
            if (s->rpn_msb == 0 && s->rpn_lsb == 0)
            {
                s->bend_range = (s->bend_range / 100) * 100 + (val < 100 ? val : 99);
                synth_set_pitch_bend(ch, s->bend * s->bend_range / 8192);
            }
            break;
        case 120:   // All Sound Off
            synth_channel_off(ch, true);
            break;
        case 121:   // Reset All Controllers (音量・ベンド幅はそのまま)
            reset_channel(ch, false);
            break;
        case 123:   // All Notes Off
            synth_channel_off(ch, false);
            break;
        default:
            break;
    }
}
static uint32_t drum_ons;
static uint32_t load_ms;
static char     err_buf[64] = "";

// ---------------------------------------------------------------- 曲の検索
static bool has_mid_ext(const char *n)
{
    size_t l = strlen(n);
    return l > 4 && (strcasecmp(n + l - 4, ".mid") == 0 || strcasecmp(n + l - 4, ".smf") == 0);
}

// 拡張子を取ったファイル名 (UTF-8 のまま)
static void strip_ext(char *dst, size_t size, const char *file)
{
    snprintf(dst, size, "%s", file);
    char *dot = strrchr(dst, '.');
    if (dot)
        *dot = 0;
}

static int scan_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int found = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && song_count < PLAYER_MAX_SONGS)
    {
        if (e->d_name[0] == '.' || !has_mid_ext(e->d_name))
            continue;
        size_t len = strlen(dir) + 1 + strlen(e->d_name) + 1;
        char *p = malloc(len);
        if (!p)
            break;
        const size_t dl = strlen(dir);
        snprintf(p, len, (dl && dir[dl - 1] == '/') ? "%s%s" : "%s/%s", dir, e->d_name);

        player_song_t *s = &songs[song_count];
        memset(s, 0, sizeof(*s));
        s->path = p;
        snprintf(s->file, sizeof(s->file), "%s", e->d_name);

        // SongList.txt に載っていないときの表示 (元と同じ: タイトル = 拡張子なしのファイル名、作者 Unknown)
        strip_ext(s->title, sizeof(s->title), e->d_name);
        snprintf(s->author, sizeof(s->author), "Unknown");

        // 下画面用: 拡張子を取り、ASCII 以外は '?' にする (下画面のコンソールは ASCII のみ)
        size_t k = 0;
        for (const char *c = s->title; *c && k < sizeof(s->ascii_name) - 1; c++)
        {
            unsigned char ch = (unsigned char)*c;
            if (ch >= 0x80)
            {
                if ((ch & 0xC0) == 0x80)
                    continue;   // UTF-8 の続きバイトは飛ばし、1 文字につき '?' を 1 つ
                ch = '?';
            }
            s->ascii_name[k++] = (char)ch;
        }
        s->ascii_name[k] = 0;

        song_count++;
        found++;
    }
    closedir(d);
    return found;
}

static int cmp_song(const void *a, const void *b)
{
    const player_song_t *x = a, *y = b;
    // SongList.txt に載った曲を先に (載った順)、残りは名前順 (元と同じ並び)
    if (x->list_order != y->list_order)
        return x->list_order < y->list_order ? -1 : 1;
    return strcasecmp(x->file, y->file);
}

// ---------------------------------------------------------------- SongList.txt (元 song_list.cpp と同じ書式)
//   ; コメント
//   FilenameHash=xxx.mid   … どの曲の情報か (ファイル名。大文字小文字は区別しない)
//   Title="曲名"           … 省略・NULL ならファイル名。"\n" で改行
//   Author="作曲者"        … 省略・NULL なら Unknown
//   Arranger="編曲者"      … 省略・NULL なら表示しない
static void unquote_trim(const char *src, char *dst, size_t max_len)
{
    size_t j = 0;
    for (size_t i = 0; src[i] && j < max_len - 1; i++)
    {
        char c = src[i];
        if (c == '"')
            continue;
        if (c == '\r' || c == '\n')
            break;
        dst[j++] = c;
    }
    dst[j] = 0;
    size_t start = 0;
    while (dst[start] == ' ' || dst[start] == '\t')
        start++;
    if (start)
        memmove(dst, dst + start, strlen(dst + start) + 1);
    int e = (int)strlen(dst) - 1;
    while (e >= 0 && (dst[e] == ' ' || dst[e] == '\t'))
        dst[e--] = 0;
}

static bool is_null_or_empty(const char *s)
{
    return !s[0] || strcasecmp(s, "null") == 0;
}

typedef struct
{
    char hash[128], title[128], author[96], arranger[96];
    bool has_title, has_author, has_arranger;
} sl_entry_t;

static void sl_commit(const sl_entry_t *en)
{
    if (!en->hash[0])
        return;
    for (int i = 0; i < song_count; i++)
    {
        player_song_t *s = &songs[i];
        if (strcasecmp(s->file, en->hash) != 0 && strcasecmp(s->path, en->hash) != 0)
            continue;
        if (en->has_title && !is_null_or_empty(en->title))
        {
            snprintf(s->title, sizeof(s->title), "%s", en->title);
            s->has_title = true;
        }
        if (en->has_author && !is_null_or_empty(en->author))
            snprintf(s->author, sizeof(s->author), "%s", en->author);
        if (en->has_arranger && !is_null_or_empty(en->arranger))
        {
            snprintf(s->arranger, sizeof(s->arranger), "%s", en->arranger);
            s->has_arranger = true;
        }
        if (s->list_order == 0x7FFFFFFF)
            s->list_order = ++songlist_entries;
        return;
    }
}

static bool load_songlist(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;

    static sl_entry_t en;   // 400 バイト強。スタックを使わない
    memset(&en, 0, sizeof(en));
    char line[512];
    bool first = true;
    while (fgets(line, sizeof(line), f))
    {
        char *l = line;
        // UTF-8 の BOM を飛ばす
        if (first && (uint8_t)l[0] == 0xEF && (uint8_t)l[1] == 0xBB && (uint8_t)l[2] == 0xBF)
            l += 3;
        first = false;
        while (*l == ' ' || *l == '\t')
            l++;
        if (!*l || *l == ';' || *l == '\r' || *l == '\n')
            continue;
        char *eq = strchr(l, '=');
        if (!eq)
            continue;

        // キー (前後の空白を除き、小文字にする)
        char key[32];
        size_t kl = (size_t)(eq - l);
        while (kl && (l[kl - 1] == ' ' || l[kl - 1] == '\t'))
            kl--;
        if (kl >= sizeof(key))
            continue;
        for (size_t i = 0; i < kl; i++)
            key[i] = (char)((l[i] >= 'A' && l[i] <= 'Z') ? l[i] + 32 : l[i]);
        key[kl] = 0;

        if (strcmp(key, "filenamehash") == 0)
        {
            sl_commit(&en);
            memset(&en, 0, sizeof(en));
            unquote_trim(eq + 1, en.hash, sizeof(en.hash));
        }
        else if (strcmp(key, "title") == 0)
        {
            unquote_trim(eq + 1, en.title, sizeof(en.title));
            en.has_title = true;
        }
        else if (strcmp(key, "author") == 0)
        {
            unquote_trim(eq + 1, en.author, sizeof(en.author));
            en.has_author = true;
        }
        else if (strcmp(key, "arranger") == 0)
        {
            unquote_trim(eq + 1, en.arranger, sizeof(en.arranger));
            en.has_arranger = true;
        }
    }
    fclose(f);
    sl_commit(&en);
    return true;
}

void player_init(void)
{
    int n_nitro = 0, n_sd = 0;
    bool nitro = nitroFSInit(NULL);
    bool fat = fatInitDefault();   // SD カード (フラッシュカートは fat:/、DSi 本体の SD は sd:/)

    if (nitro)
        n_nitro = scan_dir("nitro:/midi");
    if (fat)
    {
        // SD のルート直下と /midi/ の両方を探す (エミュレーターの SD フォルダに .mid をそのまま置ける)
        n_sd += scan_dir("fat:/");
        n_sd += scan_dir("fat:/midi");
        n_sd += scan_dir("sd:/");
        n_sd += scan_dir("sd:/midi");
    }

    for (int i = 0; i < song_count; i++)
        songs[i].list_order = 0x7FFFFFFF;   // SongList.txt に載っていない

    // 曲の情報 (ROM 同梱分 → SD の順。同じ曲が両方にあれば後のものが優先)
    int lists = 0;
    if (nitro)
        lists += load_songlist("nitro:/SongList.txt");
    if (fat)
    {
        lists += load_songlist("fat:/SongList.txt");
        lists += load_songlist("sd:/SongList.txt");
    }

    qsort(songs, song_count, sizeof(player_song_t), cmp_song);

    snprintf(storage_info, sizeof(storage_info), "ROM %d / SD %d songs, list %d", n_nitro, n_sd,
             songlist_entries);
    (void)lists;
}

int player_song_count(void)
{
    return song_count;
}

const char *player_song_name(int i)
{
    return (i >= 0 && i < song_count) ? songs[i].ascii_name : "";
}

const player_song_t *player_song(int i)
{
    return (i >= 0 && i < song_count) ? &songs[i] : NULL;
}

const char *player_storage_info(void)
{
    return storage_info;
}

const char *player_error(void)
{
    return err_buf;
}

// ---------------------------------------------------------------- 再生
void player_stop(void)
{
    playing = false;
    synth_all_off();
    drum_reset();
}

bool player_load(int index)
{
    player_stop();
    loaded = false;
    midi_close();
    // 前の曲の音色データは、曲を読む前に捨てる (大きい MIDI を読むメモリを空ける)。鳴っている音も止める
    synth_all_off();
    voice_bank_free();
    static const uint8_t piano_only[128] = {1};
    if (index < 0 || index >= song_count)
    {
        voice_bank_load(piano_only);
        return false;
    }

    cur_index = index;
    cpuStartTiming(0);
    // 流し読みで、テンポ・長さ・使う楽器だけを集める (曲全体は読まない)
    bool ok = midi_open(songs[index].path, &info);
    if (!ok)
    {
        load_ms = (u32)((u64)cpuEndTiming() * 1000 / BUS_CLOCK);
        snprintf(err_buf, sizeof(err_buf), "%s", midi_error());
        voice_bank_load(piano_only);
        return false;
    }
    // この曲で使う楽器 (プログラムチェンジ。ドラムのチャンネルは除く) の音色だけ読む。ピアノ (0) は常に
    {
        uint8_t used[128];
        memcpy(used, info.programs, sizeof(used));
        used[0] = 1;
        voice_bank_load(used);
    }
    // 曲の頭の 2 秒ぶんをリングに入れておく
    midi_fill(READ_AHEAD_SMP);
    load_ms = (u32)((u64)cpuEndTiming() * 1000 / BUS_CLOCK);
    err_buf[0] = 0;
    if (voice_bank_error()[0])
        snprintf(err_buf, sizeof(err_buf), "%s", voice_bank_error());   // 読めなかった楽器はピアノで鳴る

    memset(ch_prog, 0, sizeof(ch_prog));
    reset_channels();
    ev_pos = 0;
    drum_pos = 0;
    drum_ons = 0;
    render_until = 0;
    held_n = 0;
    view_start = 0;
    song_serial++;
    loaded = true;
    seek_pending = false;
    start_pending = true;   // 最初に合成されるホップを曲頭にする
    playing = true;
    return true;
}

// 曲の途中から再生する (シークバーのタップ。DS 版で追加)。
// 鳴っている音を止め、ファイルを頭から読み進めて、飛び先より前のプログラムチェンジ・コントロールチェンジ・
// ピッチベンドを順に反映し、チャンネルの状態 (音色・音量・パン・ペダル・ベンド) を飛び先の時点にそろえてから、
// 飛び先のホップから鳴らす。飛び先より前に打鍵されてまだ鳴っているはずの音は鳴らさない (次の打鍵から)。
// その音はノーツ表示には続きを描く (held)。
// ファイルを頭から読むので、大きな曲ほど時間がかかる (呼ぶ側で stream_mute_begin/end で挟む)。
bool player_seek(uint32_t pos_ms)
{
    if (!loaded || info.events == 0)
        return false;
    uint32_t target = (uint32_t)((uint64_t)pos_ms * STREAM_RATE / 1000);
    if (target >= info.length_samples)
        target = info.length_samples ? info.length_samples - 1 : 0;
    const uint32_t k = target / STREAM_HOP;
    target = k * STREAM_HOP;

    synth_all_off();
    drum_reset();
    memset(ch_prog, 0, sizeof(ch_prog));
    reset_channels();
    held_n = 0;
    midi_rewind();
    midi_event_t ev;
    while (midi_read_direct(&ev))
    {
        if (ev.sample >= target)
        {
            midi_unread(&ev);   // 飛び先からの最初のイベント
            break;
        }
        const midi_event_t *e = &ev;
        const uint8_t type = e->status & 0xF0, ch = e->status & 0x0F;
        if (type == 0xC0)
            ch_prog[ch] = e->d1;
        else if (type == 0xB0)
        {
            if (e->d1 != 120 && e->d1 != 123)   // 音を消すだけのものは飛ばす
                control_change(ch, e->d1, e->d2);
        }
        else if (type == 0xE0)
        {
            int32_t v = (int32_t)((e->d2 << 7) | e->d1) - 8192;
            ch_state[ch].bend = v;
            synth_set_pitch_bend(ch, v * ch_state[ch].bend_range / 8192);
        }
        else if (type == 0x90 && e->d2 > 0)
        {
            if (held_n < MAX_HELD)
                held[held_n++] = (midi_held_t){ e->sample, e->d1, ch, { 0, 0 } };
        }
        else if (type == 0x80 || type == 0x90)
        {
            // 同じチャンネル・同じ音高で一番新しい音を閉じる (ノーツ表示の対応づけと同じ)
            for (int j = held_n - 1; j >= 0; j--)
                if (held[j].note == e->d1 && held[j].ch == ch)
                {
                    held[j] = held[--held_n];
                    break;
                }
        }
    }
    synth_set_event_offset(0);
    midi_fill(target + READ_AHEAD_SMP);
    ev_pos = drum_pos = 0;   // 巻き戻したのでリングの通し番号は 0 から
    view_start = 0;
    render_until = target;
    song_serial++;
    seek_hop = k;
    seek_pending = true;
    start_pending = false;
    playing = true;
    return true;
}

uint32_t player_length_ms(void)
{
    return loaded ? (uint32_t)((uint64_t)info.length_samples * 1000 / STREAM_RATE) : 0;
}

// メインループから毎フレーム: 合成している位置の 2 秒先まで SD から読み足す
void player_pump(void)
{
    if (loaded && playing)
        midi_fill(render_until + READ_AHEAD_SMP);
}

uint32_t player_song_serial(void)
{
    return song_serial;
}

uint32_t player_view_start(const midi_held_t **h, int *n)
{
    *h = held;
    *n = held_n;
    return view_start;
}

void player_tick(uint32_t hop)
{
    if (!playing)
        return;
    if (start_pending)
    {
        start_hop = hop;
        start_pending = false;
    }
    if (seek_pending)
    {
        start_hop = hop - seek_hop;   // このホップが曲の seek_hop 番目
        seek_pending = false;
    }

    // このホップ (の終わりまで) に入るイベントを発音させる
    uint32_t until = (hop - start_hop + 1) * STREAM_HOP;
    render_until = until;
    // 次のホップのドラムの先読みまで、リングに入っていることを確かめる (ふつうは player_pump で入っている)
    midi_fill(until + STREAM_HOP);
    const midi_event_t *e;
    while ((e = midi_at(ev_pos)) != NULL && e->sample < until)
    {
        ev_pos++;
        uint8_t type = e->status & 0xF0;
        uint8_t ch = e->status & 0x0F;
        // ホップの中の位置 (曲の頭だけは遅れて来たイベントがあり得るので 0 に)。
        // ノートオン・ノートオフ・ペダル (CC64) の時刻に使う
        const uint32_t hs = until - STREAM_HOP;
#ifndef NO_SUBHOP
        const uint16_t ev_off = (uint16_t)(e->sample > hs ? e->sample - hs : 0);
#else
        const uint16_t ev_off = 0;   // 比較用: 元どおりホップの頭で
        (void)hs;
#endif

        if (type == 0xC0)
        {
            ch_prog[ch] = e->d1;
        }
        else if (type == 0xB0)
        {
            if (e->d1 == 64)
                synth_set_event_offset(ev_off);
            control_change(ch, e->d1, e->d2);
            synth_set_event_offset(0);   // ペダルの状態が変わらなかったときに残さない
        }
        else if (type == 0xE0)
        {
            // ピッチベンド: 14bit (中央 8192) × ベンド幅
            int32_t v = (int32_t)((e->d2 << 7) | e->d1) - 8192;
            ch_state[ch].bend = v;
            synth_set_pitch_bend(ch, v * ch_state[ch].bend_range / 8192);
        }
        else if (type == 0x90 && e->d2 > 0)
        {
            if (ch == DRUM_CH)
                continue;   // ドラムは下の先読みで 1 ホップ早く ARM7 に渡している
            uint16_t vi = voice_idx_from_note(e->d1, ch_prog[ch]);
            synth_set_event_offset(ev_off);
            synth_note_on(e->d1, e->d2, vi, ch, hop + NOTE_MAX_HOPS);
        }
        else if (type == 0x80 || type == 0x90)
        {
            if (ch != DRUM_CH)
            {
                synth_set_event_offset(ev_off);
                synth_note_off(e->d1, ch);
            }
        }
    }

    // ---- ドラムは 1 ホップ先読み (DS 版) ----
    // 次のホップ (hop + 1) のドラムのノートオンを今のうちに集める。main が合成の後で
    // drum_begin_hop(hop + 1) を呼び、ARM7 は丸 1 ホップかけてミックスできる
    // (結果は次のホップの合成で使う。鳴る時刻は先読みしないときと同じ)。
    // ドラムのチャンネルの音量 (CC7/11) は、その時点の値を使う (最大 1 ホップ早く反映される)。
    uint32_t drum_until = until + STREAM_HOP;
    if (drum_pos < ev_pos)
        drum_pos = ev_pos;
    while ((e = midi_at(drum_pos)) != NULL && e->sample < drum_until)
    {
        drum_pos++;
        if (e->status != (0x90 | DRUM_CH) || e->d2 == 0)
            continue;
        drum_ons++;
        // ARM7 の ADPCM ミキサーへ (Note Off は使わない)。チャンネル音量はベロシティに掛ける
        int v = (int)(((int64_t)e->d2 * channel_gain(DRUM_CH)) >> 15);
        if (v >= 1)
            drum_note_on(e->d1, (uint8_t)(v > 127 ? 127 : v),
#ifndef NO_SUBHOP
                         (uint16_t)(e->sample > until ? e->sample - until : 0));   // ホップ hop+1 の中の位置
#else
                         0);
#endif
    }
    // 再生が通り過ぎた所は空けて、次のイベントを読み足せるようにする (ドラムの先読みは ev_pos より先にいる)
    midi_release(ev_pos);
}

bool player_is_playing(void)
{
    return playing;
}

bool player_is_finished(uint32_t hop)
{
    if (!playing || start_pending || seek_pending || !midi_done() || ev_pos < midi_head())
        return false;
    uint32_t end_hop = start_hop + info.length_samples / STREAM_HOP + TAIL_HOPS;
    return (int32_t)(hop - end_hop) >= 0;
}

void player_get_status(uint32_t hop, player_status_t *st)
{
    st->index = cur_index;
    uint32_t elapsed = playing && !start_pending && (int32_t)(hop - start_hop) > 0 ? (hop - start_hop) : 0;
    st->pos_ms = (uint32_t)((uint64_t)elapsed * STREAM_HOP * 1000 / STREAM_RATE);
    st->len_ms = (uint32_t)((uint64_t)info.length_samples * 1000 / STREAM_RATE);
    st->events = info.events;
    st->note_ons = info.note_ons;
    st->cc_volume = info.cc_volume;
    st->cc_sustain = info.cc_sustain;
    st->bends = info.bends;
    st->drum_ons = drum_ons;
    st->tracks = info.tracks;
    st->load_ms = load_ms;
}

bool player_song_position(int32_t *pos)
{
    if (!playing)
        return false;
    if (start_pending)
    {
        *pos = -1;
        return true;
    }
    *pos = (int32_t)(stream_play_position() - start_hop * STREAM_HOP);
    return true;
}
