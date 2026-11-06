#include "binkw32.h"
#include "bink_config.h"
#include <string.h>
#include <stdio.h>

#ifdef USE_FFMPEG

#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#include <libavutil/imgutils.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>   // av_opt_set_* used to configure SwrContext

typedef struct {
    AVFormatContext* fmt_ctx;
    AVCodecContext*  dec_ctx;
    AVFrame*         frame;
    AVFrame*         yuv_frame;
    AVPacket*        packet;
    struct SwsContext* sws_ctx;
    SwrContext*        swr_ctx;
    int              video_stream_idx;
    int              audio_stream_idx;
    int              width;
    int              height;
    int              frame_ready;
    AVRational       frame_rate;
    int64_t          total_frames;
    // Audio state
    uint8_t*         audio_buf;
    int              audio_buf_size;
    int              audio_buf_pos;
    int              audio_sample_rate;
    int              audio_channels;
} FfmpegDecoder;

static int ffmpeg_open(FfmpegDecoder* d, const char* filename) {
    memset(d, 0, sizeof(*d));
    if (avformat_open_input(&d->fmt_ctx, filename, NULL, NULL) < 0) return -1;
    if (avformat_find_stream_info(d->fmt_ctx, NULL) < 0) { avformat_close_input(&d->fmt_ctx); return -1; }

    d->video_stream_idx = -1;
    d->audio_stream_idx = -1;
    for (unsigned i = 0; i < d->fmt_ctx->nb_streams; i++) {
        if (d->fmt_ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && d->video_stream_idx < 0)
            d->video_stream_idx = i;
        else if (d->fmt_ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && d->audio_stream_idx < 0)
            d->audio_stream_idx = i;
    }
    if (d->video_stream_idx < 0) { avformat_close_input(&d->fmt_ctx); return -1; }

    // Open video decoder
    AVCodecParameters* vpar = d->fmt_ctx->streams[d->video_stream_idx]->codecpar;
    const AVCodec* vcodec = avcodec_find_decoder(vpar->codec_id);
    if (g_binkConfig.ffmpeg_codec[0]) {
        // binkw32.ini ffmpeg_codec= forces a decoder by name; unknown names
        // fall back to the container's codec_id above.
        const AVCodec* forced = avcodec_find_decoder_by_name(g_binkConfig.ffmpeg_codec);
        if (forced) vcodec = forced;
    }
    if (!vcodec) { avformat_close_input(&d->fmt_ctx); return -1; }
    d->dec_ctx = avcodec_alloc_context3(vcodec);
    avcodec_parameters_to_context(d->dec_ctx, vpar);
    if (avcodec_open2(d->dec_ctx, vcodec, NULL) < 0) { avcodec_free_context(&d->dec_ctx); avformat_close_input(&d->fmt_ctx); return -1; }

    d->width = d->dec_ctx->width;
    d->height = d->dec_ctx->height;
    d->frame_rate = av_guess_frame_rate(d->fmt_ctx, d->fmt_ctx->streams[d->video_stream_idx], NULL);
    if (d->frame_rate.num == 0) { d->frame_rate.num = 24; d->frame_rate.den = 1; }
    d->total_frames = d->fmt_ctx->streams[d->video_stream_idx]->nb_frames;
    if (d->total_frames <= 0) {
        AVRational tb = d->fmt_ctx->streams[d->video_stream_idx]->time_base;
        int64_t dur = d->fmt_ctx->streams[d->video_stream_idx]->duration;
        if (dur > 0 && tb.den > 0) d->total_frames = av_rescale_q(dur, tb, av_inv_q(d->frame_rate));
        if (d->total_frames <= 0) d->total_frames = 1;
    }

    d->frame = av_frame_alloc();
    d->yuv_frame = av_frame_alloc();
    d->packet = av_packet_alloc();
    d->sws_ctx = sws_getContext(d->width, d->height, d->dec_ctx->pix_fmt,
                                 d->width, d->height, AV_PIX_FMT_YUV420P,
                                 SWS_BILINEAR, NULL, NULL, NULL);
    if (!d->sws_ctx) { avcodec_free_context(&d->dec_ctx); avformat_close_input(&d->fmt_ctx); return -1; }

    // av_frame_alloc() only allocates the struct. sws_scale() needs real plane
    // storage sized for the destination format — without it the conversion
    // target has width/height 0 and bink_ffmpeg_decode copies nothing at all.
    if (d->yuv_frame) {
        d->yuv_frame->format = AV_PIX_FMT_YUV420P;
        d->yuv_frame->width  = d->width;
        d->yuv_frame->height = d->height;
        if (av_frame_get_buffer(d->yuv_frame, 32) < 0) av_frame_free(&d->yuv_frame);
    }
    if (!d->yuv_frame) {
        av_packet_free(&d->packet);
        av_frame_free(&d->frame);
        sws_freeContext(d->sws_ctx);
        avcodec_free_context(&d->dec_ctx);
        avformat_close_input(&d->fmt_ctx);
        return -1;
    }

    // Open audio decoder
    if (d->audio_stream_idx >= 0) {
        AVCodecParameters* apar = d->fmt_ctx->streams[d->audio_stream_idx]->codecpar;
        const AVCodec* acodec = avcodec_find_decoder(apar->codec_id);
        if (acodec) {
            AVCodecContext* actx = avcodec_alloc_context3(acodec);
            avcodec_parameters_to_context(actx, apar);
            if (avcodec_open2(actx, acodec, NULL) == 0) {
                d->audio_sample_rate = actx->sample_rate;
                d->audio_channels = actx->ch_layout.nb_channels;
                // Create resampler to output S16 interleaved
                AVChannelLayout out_layout;
                av_channel_layout_default(&out_layout, d->audio_channels);
                d->swr_ctx = swr_alloc();
                if (d->swr_ctx) {
                    av_opt_set_chlayout(d->swr_ctx, "out_chlayout", &out_layout, 0);
                    av_opt_set_int(d->swr_ctx, "out_sample_rate", d->audio_sample_rate, 0);
                    av_opt_set_sample_fmt(d->swr_ctx, "out_sample_fmt", AV_SAMPLE_FMT_S16, 0);
                    av_opt_set_chlayout(d->swr_ctx, "in_chlayout", &actx->ch_layout, 0);
                    av_opt_set_int(d->swr_ctx, "in_sample_rate", actx->sample_rate, 0);
                    av_opt_set_sample_fmt(d->swr_ctx, "in_sample_fmt", actx->sample_fmt, 0);
                    if (swr_init(d->swr_ctx) < 0) { swr_free(&d->swr_ctx); }
                }
                avcodec_free_context(&actx);
            } else { avcodec_free_context(&actx); }
        }
    }

    return 0;
}

static BINK_NOINLINE int ffmpeg_read_frame(FfmpegDecoder* d) {
    while (av_read_frame(d->fmt_ctx, d->packet) >= 0) {
        if (d->packet->stream_index == d->video_stream_idx) {
            int ret = avcodec_send_packet(d->dec_ctx, d->packet);
            av_packet_unref(d->packet);
            if (ret >= 0) {
                ret = avcodec_receive_frame(d->dec_ctx, d->frame);
                if (ret >= 0) { d->frame_ready = 1; return 0; }
            }
        }
        av_packet_unref(d->packet);
    }
    return -1;
}

static BINK_NOINLINE void ffmpeg_close(FfmpegDecoder* d) {
    if (d->swr_ctx) { swr_free(&d->swr_ctx); }
    if (d->sws_ctx) sws_freeContext(d->sws_ctx);
    if (d->packet) av_packet_free(&d->packet);
    if (d->yuv_frame) av_frame_free(&d->yuv_frame);
    if (d->frame) av_frame_free(&d->frame);
    if (d->dec_ctx) avcodec_free_context(&d->dec_ctx);
    if (d->fmt_ctx) avformat_close_input(&d->fmt_ctx);
    if (d->audio_buf) { free(d->audio_buf); d->audio_buf = NULL; }
}

int bink_ffmpeg_open(const char* filename, int* w, int* h) {
    FfmpegDecoder* d = (FfmpegDecoder*)malloc(sizeof(FfmpegDecoder));
    if (!d) return -1;
    if (ffmpeg_open(d, filename) < 0) { free(d); return -1; }
    *w = d->width;
    *h = d->height;
    return (int)(intptr_t)d;
}

int bink_ffmpeg_open_from_handle(intptr_t handle, const char* tempPath, int* w, int* h) {
    // Open from a file handle (BINKFILEHANDLE mode)
    // Temp file is on disk, we can open it directly
    return bink_ffmpeg_open(tempPath, w, h);
}

int bink_ffmpeg_decode(int handle, uint8_t* yplane, uint8_t* uplane, uint8_t* vplane,
                        int ystride, int uvstride, int w, int h) {
    FfmpegDecoder* d = (FfmpegDecoder*)(intptr_t)handle;
    if (!d) return -1;
    if (ffmpeg_read_frame(d) < 0) return -1;
    AVFrame* f = d->frame;
    int i;
    // Convert to YUV420P if needed
    if (f->format != AV_PIX_FMT_YUV420P && d->sws_ctx) {
        av_frame_make_writable(d->yuv_frame);
        sws_scale(d->sws_ctx, (const uint8_t* const*)f->data, f->linesize,
                  0, f->height, d->yuv_frame->data, d->yuv_frame->linesize);
        f = d->yuv_frame;
    }
    // Copy Y plane
    for (i = 0; i < h && i < f->height; i++) {
        int copyW = w < f->width ? w : f->width;
        memcpy(yplane + i * ystride, f->data[0] + i * f->linesize[0], copyW);
    }
    // Copy U/V planes
    // Bink decoder outputs YV12 (data[1]=V, data[2]=U) — need swap
    // Other decoders output YUV420P (data[1]=U, data[2]=V) — no swap
    {
        int cw = (w + 1) / 2;
        int ch = (h + 1) / 2;
        // Detect Bink format: check if codec is Bink
        int is_bink = (d->fmt_ctx->video_codec_id == AV_CODEC_ID_BINKVIDEO);
        int src_u = is_bink ? 2 : 1;  // Bink: U is data[2], others: data[1]
        int src_v = is_bink ? 1 : 2;  // Bink: V is data[1], others: data[2]
        for (i = 0; i < ch && i < f->height / 2; i++) {
            int copyW = cw < f->width / 2 ? cw : f->width / 2;
            memcpy(uplane + i * uvstride, f->data[src_u] + i * f->linesize[src_u], copyW);
            memcpy(vplane + i * uvstride, f->data[src_v] + i * f->linesize[src_v], copyW);
        }
    }
    d->frame_ready = 0;
    return 0;
}

int bink_ffmpeg_decode_audio(int handle, int16_t* samples, int max_samples) {
    FfmpegDecoder* d = (FfmpegDecoder*)(intptr_t)handle;
    if (!d || d->audio_stream_idx < 0 || !d->swr_ctx) return 0;
    AVPacket* pkt = av_packet_alloc();
    while (av_read_frame(d->fmt_ctx, pkt) >= 0) {
        if (pkt->stream_index == d->audio_stream_idx) {
            // Simple decode: just return PCM data if available
            // For now return 0 (no audio decoded inline)
            break;
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    return 0;
}

void bink_ffmpeg_close(int handle) {
    FfmpegDecoder* d = (FfmpegDecoder*)(intptr_t)handle;
    if (d) { ffmpeg_close(d); free(d); }
}

int bink_ffmpeg_get_frame_count(int handle) {
    FfmpegDecoder* d = (FfmpegDecoder*)(intptr_t)handle;
    if (!d) return 0;
    return (int)d->total_frames;
}

int bink_ffmpeg_get_fps(int handle, int* num, int* den) {
    FfmpegDecoder* d = (FfmpegDecoder*)(intptr_t)handle;
    if (!d) return -1;
    *num = d->frame_rate.num;
    *den = d->frame_rate.den;
    return 0;
}

int bink_ffmpeg_seek(int handle, int frame) {
    FfmpegDecoder* d = (FfmpegDecoder*)(intptr_t)handle;
    if (!d || !d->fmt_ctx) return -1;
    AVStream* st = d->fmt_ctx->streams[d->video_stream_idx];
    int64_t ts = av_rescale_q(frame, av_inv_q(d->frame_rate), st->time_base);
    av_seek_frame(d->fmt_ctx, d->video_stream_idx, ts, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(d->dec_ctx);
    return 0;
}

int bink_ffmpeg_has_audio(int handle) {
    FfmpegDecoder* d = (FfmpegDecoder*)(intptr_t)handle;
    return (d && d->audio_stream_idx >= 0) ? 1 : 0;
}

#endif
