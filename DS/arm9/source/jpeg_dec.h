// jpeg_dec - 小さな JPEG デコーダー (ベースライン / ハフマン / 8 ビットのみ。DS 版で追加)
//
// 曲と同じ名前の .jpg を下画面に出すために使う。画像全体をメモリに展開せず、MCU ごとに
// 縮小しながら出力先 (例: 256×192 の RGB555) に縦横比を保って収める (余白は黒)。
//   ・対応: ベースライン (SOF0 / SOF1)、グレースケール・YCbCr (4:4:4 / 4:2:2 / 4:2:0 ほか)、リスタートマーカー
//   ・非対応: プログレッシブ (SOF2)、算術符号、12 ビット、CMYK、成分ごとに分かれたスキャン → エラー
//   ・大きい画像は IDCT の段で 1/2・1/4・1/8 に縮めてから (1/8 は DC 成分だけで IDCT なし)、最近傍で合わせる
// IDCT は stb_image (パブリックドメイン) と同じ整数の計算。
// PC でも同じソースをコンパイルして結果を確かめられるよう、標準 C だけで書いてある。
#pragma once
#include <stdint.h>

typedef struct
{
    // n バイトまで読んで buf に入れ、読めたバイト数を返す (終わりなら 0)
    int (*read)(void *ctx, uint8_t *buf, int n);
    void *ctx;
} jpeg_io_t;

typedef struct
{
    int width, height;    // 元の画像の大きさ
    int reduce;           // IDCT の段で縮めた倍率 (1 / 2 / 4 / 8)
} jpeg_info_t;

// 出力先 out (ow × oh、RGB555 + ビット 15) に収める。成功で 0、失敗は 0 以外で err に理由 (英語)
int jpeg_decode_fit(const jpeg_io_t *io, uint16_t *out, int ow, int oh, jpeg_info_t *info, char *err, int errlen);

// 少しずつ展開する版 (再生しながら毎フレーム少しずつ進めるため)
//   jpeg_begin: 見出しを読んで準備 (out を黒で埋める)。失敗で NULL (err に理由)。io と err は jpeg_end まで有効にしておく
//   jpeg_step : 最大 max_blocks 個の 8×8 ブロックを展開。1 = 完了、0 = まだ続く、-1 = 壊れている (err に理由)
//   jpeg_end  : 後片付け (途中でやめるときも)
typedef struct jpeg_dec jpeg_dec_t;
jpeg_dec_t *jpeg_begin(const jpeg_io_t *io, uint16_t *out, int ow, int oh, jpeg_info_t *info, char *err, int errlen);
int  jpeg_step(jpeg_dec_t *j, int max_blocks);
void jpeg_end(jpeg_dec_t *j);
