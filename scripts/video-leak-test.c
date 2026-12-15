// Mural: memory over many loops of a video for one decoder, with a choice of what happens between
// loops, to find where the Vulkan Video decoder's memory growth lives and what gives it back.
//   video-leak-test FILE MODE LOOPS EVERY HW
//   MODE  flush    - rewind and flush the decoder between loops (what Mural does)
//         reopen   - like flush, but close and reopen the decoder every EVERY loops
//         redevice - like reopen, and also recreate the GPU device every EVERY loops
//   HW    vulkan | cuda | none
// Prints the process's anonymous memory after each loop (after malloc_trim, so freed memory
// doesn't count).
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static enum AVPixelFormat want = AV_PIX_FMT_NONE;

static long anon_kb(void) {
    FILE* f = fopen("/proc/self/status", "r");
    char  l[256];
    long  v = -1;
    while (f && fgets(l, sizeof l, f))
        if (!strncmp(l, "RssAnon:", 8)) v = atol(l + 8);
    if (f) fclose(f);
    return v;
}

static enum AVPixelFormat get_format(AVCodecContext* c, const enum AVPixelFormat* p) {
    for (const enum AVPixelFormat* q = p; *q != AV_PIX_FMT_NONE; q++)
        if (*q == want) return *q;
    if (want != AV_PIX_FMT_NONE) {
        fprintf(stderr, "this decoder can't output %s\n", av_get_pix_fmt_name(want));
        return AV_PIX_FMT_NONE;
    }
    return p[0];
}

static AVBufferRef* make_device(enum AVHWDeviceType t) {
    AVBufferRef* d = NULL;
    if (t == AV_HWDEVICE_TYPE_NONE) return NULL;
    int r = av_hwdevice_ctx_create(&d, t, NULL, NULL, 0);
    if (r < 0) {
        fprintf(stderr, "can't create the %s device: %s\n", av_hwdevice_get_type_name(t), av_err2str(r));
        exit(2);
    }
    return d;
}

static AVCodecContext* open_codec(const AVStream* st, AVBufferRef* dev) {
    const AVCodec*  c   = avcodec_find_decoder(st->codecpar->codec_id);
    AVCodecContext* ctx = avcodec_alloc_context3(c);
    avcodec_parameters_to_context(ctx, st->codecpar);
    if (dev) {
        ctx->hw_device_ctx = av_buffer_ref(dev);
        ctx->get_format    = get_format;
    } else {
        ctx->thread_count = 4;
    }
    int r = avcodec_open2(ctx, c, NULL);
    if (r < 0) {
        fprintf(stderr, "can't open the decoder: %s\n", av_err2str(r));
        exit(2);
    }
    return ctx;
}

int main(int argc, char** argv) {
    if (argc < 6) {
        fprintf(stderr, "usage: %s FILE flush|reopen|redevice LOOPS EVERY vulkan|cuda|none\n", argv[0]);
        return 1;
    }
    const char* mode  = argv[2];
    const int   loops = atoi(argv[3]), every = atoi(argv[4]) > 0 ? atoi(argv[4]) : 1;
    enum AVHWDeviceType t = AV_HWDEVICE_TYPE_NONE;
    if (!strcmp(argv[5], "vulkan")) t = AV_HWDEVICE_TYPE_VULKAN, want = AV_PIX_FMT_VULKAN;
    if (!strcmp(argv[5], "cuda")) t = AV_HWDEVICE_TYPE_CUDA, want = AV_PIX_FMT_CUDA;
    av_log_set_level(AV_LOG_ERROR);

    AVFormatContext* fmt = NULL;
    if (avformat_open_input(&fmt, argv[1], NULL, NULL) < 0 || avformat_find_stream_info(fmt, NULL) < 0) {
        fprintf(stderr, "can't open %s\n", argv[1]);
        return 2;
    }
    const int        si  = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    const AVStream*  st  = fmt->streams[si];
    AVBufferRef*     dev = make_device(t);
    AVCodecContext*  ctx = open_codec(st, dev);
    AVPacket*        pkt = av_packet_alloc();
    AVFrame*         frm = av_frame_alloc();
    long             base = 0;
    long             frames = 0;

    printf("%s, %s, reopen every %d loops\n", argv[5], mode, every);
    for (int loop = 1; loop <= loops; loop++) {
        if (loop > 1) {
            avformat_seek_file(fmt, si, INT64_MIN, 0, 0, 0);
            const int change = (loop - 1) % every == 0;
            if (change && (!strcmp(mode, "reopen") || !strcmp(mode, "redevice"))) {
                avcodec_free_context(&ctx);
                if (!strcmp(mode, "redevice")) {
                    av_buffer_unref(&dev);
                    dev = make_device(t);
                }
                ctx = open_codec(st, dev);
            } else {
                avcodec_flush_buffers(ctx);
            }
        }
        int eof = 0;
        while (1) {
            int r = avcodec_receive_frame(ctx, frm);
            if (r == 0) { frames++; av_frame_unref(frm); continue; }
            if (r == AVERROR_EOF) break;
            if (r != AVERROR(EAGAIN)) { fprintf(stderr, "decode error: %s\n", av_err2str(r)); return 3; }
            if (eof) break;
            if (av_read_frame(fmt, pkt) < 0) { avcodec_send_packet(ctx, NULL); eof = 1; continue; }
            if (pkt->stream_index == si) avcodec_send_packet(ctx, pkt);
            av_packet_unref(pkt);
        }
        malloc_trim(0);
        const long a = anon_kb();
        if (loop == 2) base = a;
        printf("loop %3d  anonymous %6.1f MiB  (%+.1f since loop 2)  frames %ld\n", loop, a / 1024.0,
               loop >= 2 ? (a - base) / 1024.0 : 0.0, frames);
        fflush(stdout);
    }
    avcodec_free_context(&ctx);
    av_buffer_unref(&dev);
    malloc_trim(0);
    printf("after closing everything: anonymous %.1f MiB\n", anon_kb() / 1024.0);
    av_packet_free(&pkt);
    av_frame_free(&frm);
    avformat_close_input(&fmt);
    return 0;
}
