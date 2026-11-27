// ARM7 メイン (独自コード)
// ・libnds 標準 ARM7 と同等の初期化 (サウンド・入力・電源ボタン)
// ・ADPCM ドラムのソフトウェアミキサー (ARM9 から FIFO で頼まれたホップを合成する)
#include <nds.h>
#include <string.h>

#include "drum_mix.h"
#include "drum_shared.h"

static volatile bool exit_loop = false;

// FIFO 割り込みで受け取った要求 (処理は割り込みの外 = メインループで行う)
static volatile uint32_t pending_cmd;
static volatile bool     has_pending;
static drum_shared_t    *shared;

static void power_button_callback(void)
{
    exit_loop = true;
}

static void vblank_handler(void)
{
    inputGetAndSend(); // ボタン・タッチ情報を ARM9 へ送る
}

static void drum_fifo_handler(u32 value, void *userdata)
{
    (void)userdata;
    pending_cmd = value;
    has_pending = true;
}

static void do_mix(void)
{
    drum_shared_t *sh = shared;

    cpuStartTiming(0);
    if (sh->reset)
    {
        drum_mix_reset();
        sh->reset = 0;
    }
    uint32_t n = sh->n_events;
    if (n > DRUM_MAX_EVENTS)
        n = DRUM_MAX_EVENTS;
    for (uint32_t i = 0; i < n; i++)
        drum_mix_note_on(sh->ev_note[i], sh->ev_vel[i], sh->ev_off[i]);

    // 元と同じく、0 クリアしたバッファに加算する。
    // ARM7 からメインRAMへの読み書きは遅いので、ARM7 の WRAM 上のバッファで全ボイスを足してから
    // 最後に 1 回だけ共有領域へ書き出す (ARM9 は共有領域をキャッシュなしで読むので、そのまま書けばよい)
    static int32_t mixbuf[DRUM_HOP];
    memset(mixbuf, 0, sizeof(mixbuf));
    drum_mix_render(mixbuf, DRUM_HOP);
    memcpy(sh->out, mixbuf, sizeof(mixbuf));

    sh->active_voices = drum_mix_active_count();
    if (sh->active_voices > sh->voices_max)
        sh->voices_max = sh->active_voices;
    uint32_t cyc = cpuEndTiming();   // ARM7 はバスクロック = CPU クロック (33.5MHz)
    sh->arm7_cycles = cyc;
    if (cyc > sh->arm7_cycles_max)
        sh->arm7_cycles_max = cyc;
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    enableSound();
    readUserSettings();

    irqInit();
    initClockIRQTimer(3);
    fifoInit();
    touchInit();

    installSoundFIFO();   // ARM9 の soundPlaySample() 等を受け付ける
    installSystemFIFO();

    setPowerButtonCB(power_button_callback);

    irqSet(IRQ_VBLANK, vblank_handler);
    irqEnable(IRQ_VBLANK);

    fifoSetValue32Handler(DRUM_FIFO_CH, drum_fifo_handler, NULL);

    while (!exit_loop)
    {
        if (!has_pending)
        {
            // FIFO 受信か VBlank まで眠る (KEEP_FLAGS: 直前に来ていればすぐ戻る)
            swiIntrWait(INTRWAIT_KEEP_FLAGS, IRQ_FIFO_NOT_EMPTY | IRQ_VBLANK);
            continue;
        }

        int old = enterCriticalSection();
        uint32_t cmd = pending_cmd;
        has_pending = false;
        leaveCriticalSection(old);

        switch (cmd & DRUM_CMD_MASK)
        {
            case DRUM_CMD_INIT:
                shared = (drum_shared_t *)(cmd & DRUM_ARG_MASK);
                drum_mix_init(shared->pcm, shared->pcm_off, shared->map);
                fifoSendValue32(DRUM_FIFO_CH, DRUM_REPLY_INIT_OK);
                break;

            case DRUM_CMD_STREAM_START:
                // 左右 2 チャンネルを同じ設定で用意し、続けて有効にする (同時に鳴り始める)
                if (shared)
                {
                    drum_shared_t *sh = shared;
                    const int chs[2] = { STREAM_CH_L, STREAM_CH_R };
                    const int16_t *src[2] = { sh->stream_l, sh->stream_r };
                    for (int i = 0; i < 2; i++)
                    {
                        SCHANNEL_CR(chs[i]) = 0;
                        SCHANNEL_SOURCE(chs[i]) = (u32)src[i];
                        SCHANNEL_TIMER(chs[i]) = (u16)(65536 - sh->stream_timer);
                        SCHANNEL_REPEAT_POINT(chs[i]) = 0;
                        SCHANNEL_LENGTH(chs[i]) = sh->stream_bytes >> 2;   // 32bit 単位
                    }
                    const u32 cr = SCHANNEL_ENABLE | SOUNDXCNT_REPEAT | SOUNDXCNT_FORMAT_16BIT |
                                   SOUNDXCNT_VOL_MUL(127) | SOUNDXCNT_VOL_DIV_1;
                    int old = enterCriticalSection();
                    SCHANNEL_CR(STREAM_CH_L) = cr | SOUNDXCNT_PAN(0);
                    SCHANNEL_CR(STREAM_CH_R) = cr | SOUNDXCNT_PAN(127);
                    leaveCriticalSection(old);
                }
                fifoSendValue32(DRUM_FIFO_CH, DRUM_REPLY_STREAM);
                break;

            case DRUM_CMD_STREAM_STOP:
                SCHANNEL_CR(STREAM_CH_L) = 0;
                SCHANNEL_CR(STREAM_CH_R) = 0;
                fifoSendValue32(DRUM_FIFO_CH, DRUM_REPLY_STREAM);
                break;

            case DRUM_CMD_MIX:
                if (shared)
                    do_mix();
                fifoSendValue32(DRUM_FIFO_CH, cmd & DRUM_ARG_MASK);   // 終わったホップ番号を返す
                break;
        }
    }

    return 0;
}
