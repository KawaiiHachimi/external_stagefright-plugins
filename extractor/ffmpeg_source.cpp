/*
 * Copyright 2012 Michael Chen <omxcodec@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

//#define LOG_NDEBUG 0
#define LOG_TAG "FFSource"
#include <log/log.h>

#include <sys/cdefs.h>
#include <inttypes.h>
#include <stdlib.h>

#include <media/MediaExtractorPluginApi.h>
#include <media/stagefright/DataSourceBase.h>
#include <media/stagefright/MediaErrors.h>

extern "C" {
#include <libavformat/avformat.h>
#include <libavformat/url.h>
#include <libavutil/avutil.h>
}

namespace android {

class FFSource
{
public:
    void set(CDataSource *s);
    void reset();
    int init_check();
    int read(unsigned char *buf, size_t size);
    int64_t seek(int64_t pos);
    off64_t getSize();

protected:
    CDataSource *mSource;
    int64_t mOffset;
    uint32_t mFlags;
};

void FFSource::set(CDataSource *s)
{
    mSource = s;
    mOffset = 0;
    mFlags = s->flags(s->handle);

    ALOGV("FFSource[%p]: flags=%08x", mSource, mFlags);
}

void FFSource::reset()
{
    ALOGV("FFSource[%p]: reset", mSource);
    mSource = NULL;
}

int FFSource::init_check()
{
    ALOGV("FFSource[%p]: init_check", mSource);
    return 0;
}

int FFSource::read(unsigned char *buf, size_t size)
{
    ssize_t n = 0;

    n = mSource->readAt(mSource->handle, mOffset, buf, size);
    if (n == ERROR_END_OF_STREAM ||
            // For local file source, 0 bytes read means EOS.
            (n == 0 && (mFlags & DataSourceBase::kIsLocalFileSource) != 0)) {
        ALOGV("FFSource[%p]: end-of-stream", mSource);
        return AVERROR_EOF;
    } else if (n < 0) {
        ALOGE("FFSource[%p]: readAt failed (%zu)", mSource, n);
        return n == UNKNOWN_ERROR ? AVERROR(errno) : n;
    }
    if (n > 0) {
        ALOGV("FFsource[%p]: read = %zd", mSource, n);
        mOffset += n;
    }

    return n;
}

int64_t FFSource::seek(int64_t pos)
{
    ALOGV("FFSource[%p]: seek = %" PRId64, mSource, pos);
    mOffset = pos;
    return 0;
}

off64_t FFSource::getSize()
{
    off64_t sz = -1;

    if (mSource->getSize(mSource->handle, &sz) != OK) {
         ALOGE("FFSource[%p] getSize failed", mSource);
         return AVERROR(errno);
    }
    ALOGV("FFsource[%p] size = %" PRId64, mSource, sz);

    return sz;
}

/////////////////////////////////////////////////////////////////

static int android_read_packet(void *opaque, uint8_t *buf, int buf_size)
{
    FFSource* ffs = (FFSource *)opaque;
    int ret = ffs->read(buf, buf_size);
    return ret == 0 ? AVERROR_EOF : ret;
}

static int64_t android_seek_packet(void *opaque, int64_t offset, int whence)
{
    FFSource* ffs = (FFSource*)opaque;

    if (whence == AVSEEK_SIZE) {
        return ffs->getSize();
    }

    if (whence == SEEK_SET) {
        ffs->seek(offset);
        return offset;
    }
    
    // ffsource only implements absolute seek, FFmpeg shouldn't use SEEK_CUR if 
    // it's an absolute position seek, but we handle it just in case if needed.
    return -1;
}

extern "C" AVIOContext *create_android_avio_context(const char *url)
{
    CDataSource *source = NULL;
    char url_check[PATH_MAX] = {0};

    ALOGV("android source begin open");

    if (!url) {
        ALOGE("android url is null!");
        return NULL;
    }

    ALOGV("android open, url: %s", url);
    sscanf(url + strlen("android-source:"), "%p", &source);
    if(source == NULL){
        ALOGE("ffmpeg open data source error! (invalid source)");
        return NULL;
    }

    snprintf(url_check, sizeof(url_check), "android-source:%p", source);

    if (strcmp(url_check, url) != 0) {
        char uri[PATH_MAX] = {0};
        if (!source->getUri(source->handle, uri, sizeof(uri))) {
            ALOGE("ffmpeg open data source error! (source uri)");
            return NULL;
        }

        snprintf(url_check, sizeof(url_check), "android-source:%p|file:%s", source, uri);

        if (strcmp(url_check, url) != 0) {
            ALOGE("ffmpeg open data source error! (url check)");
            return NULL;
        }
    }

    ALOGV("ffmpeg open android data source success, source ptr: %p", source);

    FFSource *ffs = new FFSource();
    ffs->set(source);

    int buf_size = 32768;
    uint8_t *buf = (uint8_t *)av_malloc(buf_size);
    if (!buf) {
        delete ffs;
        return NULL;
    }

    // Allocate AVIOContext. AVIO_FLAG_READ indicates read-only.
    AVIOContext *avioCtx = avio_alloc_context(buf, buf_size, 0, ffs, android_read_packet, NULL, android_seek_packet);
    if (!avioCtx) {
        av_free(buf);
        delete ffs;
        return NULL;
    }

    ALOGV("android AVIOContext open success");
    return avioCtx;
}

extern "C" void free_android_avio_context(AVIOContext *pb)
{
    if (pb) {
        FFSource *ffs = (FFSource *)pb->opaque;
        if (ffs) {
            ffs->reset();
            delete ffs;
        }
        av_freep(&pb->buffer);
        avio_context_free(&pb);
    }
}

}  // namespace android
