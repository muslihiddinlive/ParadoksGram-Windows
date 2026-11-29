#!/usr/bin/env python3
"""
ParadoksGram video patch (weak PCs).

Run from the repository root:   python3 apply_paradoks_video_patch.py

What it changes:
1. NV12 -> YUV420P compatibility copy before the OpenGL upload.
   Hardware decoding gives NV12 frames; the NV12 texture path is the likely
   source of the green video on old GPUs. Software decoding (YUV420P) never
   went through that path, so the planar path is the proven one.
   Toggle: "streaming-nv12-compat" (default ON).
2. "Fast video decoding" option: skips the deblocking filter on non-reference
   frames and uses a cheaper swscale filter. Toggle: "ffmpeg-fast-decode"
   (default ON for CPUs with 4 threads or fewer).

Every edit must match exactly once, otherwise nothing is written for that
file and the script tells you which edit failed. Safe to run twice.
"""
import sys
from pathlib import Path

H = "Telegram/SourceFiles/media/streaming/media_streaming_video_track.h"
CPP = "Telegram/SourceFiles/media/streaming/media_streaming_video_track.cpp"
FF = "Telegram/SourceFiles/ffmpeg/ffmpeg_utility.cpp"

EDITS = {
    H: [
        (
            "\t\tFFmpeg::FramePointer transferred;\n"
            "\t\tQImage original;\n",
            "\t\tFFmpeg::FramePointer transferred;\n"
            "\t\tFFmpeg::FramePointer planar; // NV12 -> YUV420P copy.\n"
            "\t\tQImage original;\n",
        ),
    ],
    CPP: [
        (
            '#include "base/debug_log.h"\n'
            "\n"
            "#ifdef Q_OS_MAC\n",
            '#include "base/debug_log.h"\n'
            '#include "base/options.h"\n'
            "\n"
            "#include <cstring>\n"
            "\n"
            "#ifdef Q_OS_MAC\n",
        ),
        (
            "using ::Media::ValidFrameSize;\n",
            "using ::Media::ValidFrameSize;\n"
            "\n"
            'const char kOptionNV12Compat[] = "streaming-nv12-compat";\n'
            "\n"
            "base::options::toggle OptionNV12Compat({\n"
            "\t.id = kOptionNV12Compat,\n"
            '\t.name = "NV12 video compatibility",\n'
            '\t.description = "Convert hardware-decoded NV12 frames to planar"\n'
            '\t\t" YUV420 before uploading them to OpenGL. Fixes green video"\n'
            '\t\t" on GPUs where NV12 textures are not sampled correctly.",\n'
            "\t.defaultValue = true,\n"
            "});\n"
            "\n"
            "// Copies an NV12 frame into planar YUV420P, reusing target buffers.\n"
            "[[nodiscard]] bool ConvertNV12ToYUV420(\n"
            "\t\tnot_null<AVFrame*> source,\n"
            "\t\tFFmpeg::FramePointer &target) {\n"
            "\tconst auto width = source->width;\n"
            "\tconst auto height = source->height;\n"
            "\tif (width <= 0\n"
            "\t\t|| height <= 0\n"
            "\t\t|| !source->data[0]\n"
            "\t\t|| !source->data[1]\n"
            "\t\t|| source->linesize[0] <= 0\n"
            "\t\t|| source->linesize[1] <= 0) {\n"
            "\t\treturn false;\n"
            "\t}\n"
            "\tif (!target\n"
            "\t\t|| !target->buf[0]\n"
            "\t\t|| target->format != AV_PIX_FMT_YUV420P\n"
            "\t\t|| target->width != width\n"
            "\t\t|| target->height != height) {\n"
            "\t\ttarget = FFmpeg::MakeFramePointer();\n"
            "\t\tif (!target) {\n"
            "\t\t\treturn false;\n"
            "\t\t}\n"
            "\t\ttarget->format = AV_PIX_FMT_YUV420P;\n"
            "\t\ttarget->width = width;\n"
            "\t\ttarget->height = height;\n"
            "\t\tif (av_frame_get_buffer(target.get(), 32) < 0) {\n"
            "\t\t\ttarget = nullptr;\n"
            "\t\t\treturn false;\n"
            "\t\t}\n"
            "\t}\n"
            "\tconst auto dst = target.get();\n"
            "\tfor (auto y = 0; y != height; ++y) {\n"
            "\t\tstd::memcpy(\n"
            "\t\t\tdst->data[0] + y * dst->linesize[0],\n"
            "\t\t\tsource->data[0] + y * source->linesize[0],\n"
            "\t\t\twidth);\n"
            "\t}\n"
            "\tconst auto chromaWidth = AV_CEIL_RSHIFT(width, 1);\n"
            "\tconst auto chromaHeight = AV_CEIL_RSHIFT(height, 1);\n"
            "\tfor (auto y = 0; y != chromaHeight; ++y) {\n"
            "\t\tconst auto from = source->data[1] + y * source->linesize[1];\n"
            "\t\tauto u = dst->data[1] + y * dst->linesize[1];\n"
            "\t\tauto v = dst->data[2] + y * dst->linesize[2];\n"
            "\t\tfor (auto x = 0; x != chromaWidth; ++x) {\n"
            "\t\t\tu[x] = from[2 * x];\n"
            "\t\t\tv[x] = from[2 * x + 1];\n"
            "\t\t}\n"
            "\t}\n"
            "\treturn true;\n"
            "}\n",
        ),
        (
            "\tconst auto frameWithData = frame->transferred\n"
            "\t\t? frame->transferred.get()\n"
            "\t\t: frame->decoded.get();\n"
            "\tif ((frameWithData->format == AV_PIX_FMT_YUV420P\n",
            "\tauto frameWithData = frame->transferred\n"
            "\t\t? frame->transferred.get()\n"
            "\t\t: frame->decoded.get();\n"
            "\tif (frameWithData->format == AV_PIX_FMT_NV12\n"
            "\t\t&& !requireARGB32()\n"
            "\t\t&& OptionNV12Compat.value()\n"
            "\t\t&& ConvertNV12ToYUV420(frameWithData, frame->planar)) {\n"
            "\t\tframeWithData = frame->planar.get();\n"
            "\t}\n"
            "\tif ((frameWithData->format == AV_PIX_FMT_YUV420P\n",
        ),
    ],
    FF: [
        (
            "#include <QImage>\n#include <cmath>\n",
            "#include <QImage>\n#include <QThread>\n#include <cmath>\n",
        ),
        (
            "base::options::option<int> OptionFFmpegThreadCount({\n"
            "\t.id = kOptionFFmpegThreadCount,\n"
            '\t.name = "Video decoding thread count",\n'
            '\t.description = "Override FFmpeg\'s thread pool thread count.",\n'
            "});\n",
            "base::options::option<int> OptionFFmpegThreadCount({\n"
            "\t.id = kOptionFFmpegThreadCount,\n"
            '\t.name = "Video decoding thread count",\n'
            '\t.description = "Override FFmpeg\'s thread pool thread count.",\n'
            "});\n"
            "\n"
            'const char kOptionFFmpegFastDecode[] = "ffmpeg-fast-decode";\n'
            "\n"
            "base::options::toggle OptionFFmpegFastDecode({\n"
            "\t.id = kOptionFFmpegFastDecode,\n"
            '\t.name = "Fast video decoding (weak PCs)",\n'
            '\t.description = "Skip the deblocking filter on non-reference"\n'
            '\t\t" frames and use a cheaper color conversion. Slightly lower"\n'
            '\t\t" quality, noticeably less CPU. On by default for CPUs with"\n'
            '\t\t" 4 threads or fewer.",\n'
            "\t.defaultValue = (QThread::idealThreadCount() <= 4),\n"
            "});\n",
        ),
        (
            '\tav_opt_set_int(context, "refcounted_frames", 1, 0);\n',
            '\tav_opt_set_int(context, "refcounted_frames", 1, 0);\n'
            "\tif (OptionFFmpegFastDecode.value()\n"
            "\t\t&& context->codec_type == AVMEDIA_TYPE_VIDEO) {\n"
            "\t\t// Deblocking of non-reference frames can be skipped without\n"
            "\t\t// error propagation, it saves CPU on weak machines.\n"
            "\t\tcontext->skip_loop_filter = AVDISCARD_NONREF;\n"
            "\t}\n",
        ),
        (
            "\t\tAVPixelFormat(dstFormat),\n"
            "\t\t0,\n"
            "\t\tnullptr,\n",
            "\t\tAVPixelFormat(dstFormat),\n"
            "\t\tOptionFFmpegFastDecode.value() ? SWS_BILINEAR : 0,\n"
            "\t\tnullptr,\n",
        ),
    ],
}


def apply(root: Path) -> int:
    failed = False
    pending = {}
    for rel, edits in EDITS.items():
        path = root / rel
        if not path.exists():
            print(f"[xato] fayl topilmadi: {rel}")
            failed = True
            continue
        text = path.read_bytes().decode("utf-8")
        crlf = "\r\n" in text
        if crlf:
            text = text.replace("\r\n", "\n")
        changed = False
        for i, (old, new) in enumerate(edits, 1):
            if new in text:
                print(f"[bor]   {rel} #{i}: allaqachon qo'llangan")
                continue
            count = text.count(old)
            if count != 1:
                print(f"[xato]  {rel} #{i}: eski matn {count} marta topildi (1 kerak)")
                failed = True
                continue
            text = text.replace(old, new)
            changed = True
            print(f"[ok]    {rel} #{i}")
        if changed:
            if crlf:
                text = text.replace("\n", "\r\n")
            pending[path] = text.encode("utf-8")
    if failed:
        print("\nHech narsa yozilmadi. Xato chiqqan joyni menga yuboring.")
        return 1
    for path, data in pending.items():
        path.write_bytes(data)
    print("\nTayyor." if pending else "\nO'zgartirish kerak emas.")
    return 0


if __name__ == "__main__":
    sys.exit(apply(Path.cwd()))
