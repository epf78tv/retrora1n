typedef struct {
    int fd;
    short events, revents;
} WaitFD;
extern int poll(WaitFD *, unsigned, int);
extern int socketpair(int, int, int, int *);
extern int setsockopt(int, int, int, const void *, unsigned);
extern int posix_spawn_file_actions_init(void **);
extern int posix_spawn_file_actions_adddup2(void **, int, int);
extern int posix_spawn_file_actions_addclose(void **, int);
extern int posix_spawn_file_actions_destroy(void **);
extern int posix_spawn(int *, const char *, void **, void *, char *const *, char *const *);
extern int waitpid(int, int *, int);
extern int shutdown(int, int);
extern int kill(int, int);
static int read_data(int fd, void *dst, unsigned count) {
    unsigned char *p = dst;
    while (count) {
        WaitFD w = {fd, 1, 0};
        if (poll(&w, 1, 3500) != 1)
            return -1;
        long n = read(fd, p, count);
        if (n < 1)
            return -1;
        count -= n;
        p += n;
    }
    return 0;
}
static int write_data(int fd, const void *src, unsigned count) {
    const unsigned char *p = src;
    while (count) {
        long n = write(fd, p, count);
        if (n < 1)
            return -1;
        count -= n;
        p += n;
    }
    return 0;
}
static int spawn_h9(int *child, int *socket_fd, char *mode, char *arg, bool frames) {
    int fd[2];
    void *act = NULL;
    *child = 0;
    *socket_fd = -1;
    if (socketpair(1, 1, 0, fd))
        return -1;
    int one = 1, err = -1;
    if (fd[0] < 3 || fd[1] < 3 || (frames && setsockopt(fd[0], 0xffff, 0x1022, &one, 4)) ||
        posix_spawn_file_actions_init(&act))
        goto done;
    char *av[] = {"/private/var/db/skeuse-d10-camera/h9stream", mode, arg, NULL};
    char *env[] = {"PATH=/bin:/usr/bin:/usr/sbin:/sbin", "HOME=/var/mobile", NULL};
    if (!posix_spawn_file_actions_adddup2(&act, fd[1], 0) &&
        (!frames || !posix_spawn_file_actions_adddup2(&act, fd[1], 1)) &&
        !posix_spawn_file_actions_addclose(&act, fd[0]) &&
        !posix_spawn_file_actions_addclose(&act, fd[1]))
        err = posix_spawn(child, av[0], &act, NULL, av, env);
    posix_spawn_file_actions_destroy(&act);
done:
    close(fd[1]);
    if (err) {
        close(fd[0]);
        *child = 0;
    } else {
        *socket_fd = fd[0];
    }
    return err;
}
static void reap_child(int *child, int *socket_fd, unsigned polls) {
    if (*socket_fd >= 3)
        close(*socket_fd);
    *socket_fd = -1;
    if (*child <= 1)
        return;
    int *(*error_code)(void) = dlsym(RTLD_DEFAULT, "__error");
    for (unsigned i = 0; i <= polls + 50; i++) {
        int result = waitpid(*child, NULL, 1);
        /* Darwin: EINTR=4, ECHILD=10. Other errors retain the PID for retry. */
        int error = result < 0 && error_code ? *error_code() : 0;
        if (result == *child || (result < 0 && error == 10)) {
            *child = 0;
            return;
        }
        if (result < 0 && error != 4)
            return;
        if (i == polls)
            kill(*child, 15);
        if (i == polls + 25)
            kill(*child, 9);
        if (i < polls + 50)
            usleep(20000);
    }
}
static void d10_stop_torch_child(H6Stream *st) {
    reap_child(&st->torch_child, &st->torch_fd, 10);
}
static void d10_set_standalone_torch(H6Stream *st, unsigned milli) {
    if (st->channel != 0)
        return;
    d10_stop_torch_child(st);
    if (st->child > 1)
        reap_child(&st->child, &st->fd, 0);
    if (!milli || st->torch_child > 1 || st->child > 1)
        return;
    char level[16];
    snprintf(level, sizeof level, "%u", milli > 1000 ? 1000 : milli);
    spawn_h9(&st->torch_child, &st->torch_fd, "t", level, false);
}
static void *pump(void *arg) {
    H6Stream *st = arg;
    unsigned w = st->out_w, h = st->out_h;
    /* SNEL preview, SNEM focus, SNEF flash, SNEA auto-flash, SNET torch. */
    uint32_t req[] = {0x534e454c, w, h}, header[3];
    CFMutableDictionaryRef attrs = dict_create(), props = dict_create();
    if (!attrs || !props) {
        if (attrs)
            p_CFRelease(attrs);
        if (props)
            p_CFRelease(props);
        shutdown(st->fd, 2);
        return NULL;
    }
    p_CFDictionarySetValue(attrs, *p_kCVPixelBufferIOSurfacePropertiesKey, props);
    p_CFRelease(props);
    while (st->running) {
        if (!st->channel && __atomic_exchange_n(&st->pending_torch, 0, __ATOMIC_ACQ_REL)) {
            uint32_t treq[3] = {0x534e4554, __atomic_load_n(&st->torch_milli, __ATOMIC_ACQUIRE), 0};
            uint32_t tack[3];
            if (write_data(st->fd, treq, sizeof treq) || read_data(st->fd, tack, sizeof tack) ||
                tack[0] != treq[0] || tack[1] != treq[1] || tack[2] != treq[2])
                break;
        }
        if (p_CMBufferQueueGetBufferCount(st->preview_queue) >= 4 &&
            !__atomic_load_n(&st->pending_still, __ATOMIC_ACQUIRE)) {
            usleep(20000);
            continue;
        }

        unsigned shot = __atomic_exchange_n(&st->pending_still, 0, __ATOMIC_ACQ_REL);
        unsigned fl = shot && !st->channel ? shot - 1u : 0;
        if (fl == 1)
            req[0] = 0x534e4546;
        else if (fl == 2)
            req[0] = 0x534e4541;
        else
            req[0] = __atomic_exchange_n(&st->pending_af, 0, __ATOMIC_ACQ_REL)
                         ? 0x534e454d : 0x534e454c;
        if (write_data(st->fd, req, sizeof req) || read_data(st->fd, header, sizeof header) ||
            header[0] != req[0] ||
            header[1] != w || header[2] != h)
            break;
        CVPixelBufferRef out_pb = NULL;
        if (p_CVPixelBufferCreate(NULL, w, h, 0x42475241, attrs, &out_pb) || !out_pb)
            break;
        IOSurfaceRef surf = p_CVPixelBufferGetIOSurface(out_pb);
        if (!surf || p_IOSurfaceLock(surf, 0, NULL)) {
            p_CFRelease(out_pb);
            break;
        }
        size_t stride = p_IOSurfaceGetBytesPerRow(surf);
        unsigned char *ptr = p_IOSurfaceGetBaseAddress(surf);
        int bad = !ptr || stride < w * 4;
        if (!bad && stride == w * 4)
            bad = read_data(st->fd, ptr, w * h * 4);
        else
            for (unsigned y = 0; !bad && y < h; y++)
                bad = read_data(st->fd, ptr + y * stride, w * 4);
        p_IOSurfaceUnlock(surf, 0, NULL);
        if (bad || !st->running) {
            p_CFRelease(out_pb);
            break;
        }
        if (!st->active_fmt_desc &&
            p_CMVideoFormatDescriptionCreateForImageBuffer(NULL, out_pb, &st->active_fmt_desc)) {
            p_CFRelease(out_pb);
            break;
        }
        st->frame_count++;
        int64_t ns = p_FigHostTimeToNanoseconds(mach_absolute_time());
        CMSampleTimingInfo timing;
        timing.duration = *p_kCMTimeInvalid;
        timing.presentationTimeStamp = p_CMTimeMake(ns, 1000000000);
        timing.decodeTimeStamp = *p_kCMTimeInvalid;

        CFMutableDictionaryRef meta = build_frame_metadata(st);

        if (p_CMBufferQueueGetBufferCount(st->preview_queue) < 5) {
            CMSampleBufferRef sbuf = NULL;
            OSStatus err = p_CMSampleBufferCreateForImageBuffer(
                NULL, out_pb, true, NULL, NULL, st->active_fmt_desc, &timing, &sbuf);
            if (err == 0 && sbuf) {
                if (meta && p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary) {
                    p_CMSetAttachment(sbuf,
                                      *p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary,
                                      meta, kCMAttachmentMode_ShouldPropagate);
                }
                OSStatus qerr = p_CMBufferQueueEnqueue(st->preview_queue, sbuf);
                if (st->frame_count <= 5 || qerr != 0) {
                    h6log("[h6isp] ch=%u preview enqueue frame #%u -> err=%d\n", st->channel,
                          st->frame_count, (int)qerr);
                }
                p_CFRelease(sbuf);
            } else {
                h6log("[h6isp] FAIL: CMSampleBufferCreateForImageBuffer preview err=%d\n",
                      (int)err);
            }
        }

        if (shot) {
            st->still_count++;
            CMSampleBufferRef still_sbuf = NULL;
            OSStatus err = p_CMSampleBufferCreateForImageBuffer(
                NULL, out_pb, true, NULL, NULL, st->active_fmt_desc, &timing, &still_sbuf);
            if (err == 0 && still_sbuf) {
                if (meta && p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary) {
                    p_CMSetAttachment(still_sbuf,
                                      *p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary,
                                      meta, kCMAttachmentMode_ShouldPropagate);
                }
                OSStatus qerr = p_CMBufferQueueEnqueue(st->still_queue, still_sbuf);
                h6log("[h6isp] ch=%u STILL #%u enqueued on frame #%u -> err=%d\n", st->channel,
                      st->still_count, st->frame_count, (int)qerr);
                p_CFRelease(still_sbuf);
            } else {
                h6log("[h6isp] FAIL: CMSampleBufferCreateForImageBuffer still err=%d\n", (int)err);
            }
        }

        if (meta)
            p_CFRelease(meta);
        p_CFRelease(out_pb);
        usleep(24000);
    }
    p_CFRelease(attrs);
    shutdown(st->fd, 2);
    h6log("[D10] stream %u finished after %u frames\n", st->channel, st->frame_count);
    return NULL;
}
static OSStatus h6_stream_start(FigCaptureStreamRef ref) {
    H6Stream *st = p_CMBaseObjectGetDerivedStorage(ref);
    if (!st || st->channel > 1)
        return -1;
    pthread_mutex_lock(&st->lock);
    if (st->running) {
        pthread_mutex_unlock(&st->lock);
        return 0;
    }
    int i = st->format_index;
    if (i < 0 || i >= st->num_formats)
        i = 0;
    unsigned w = st->alt_w && st->alt_h ? st->alt_w : st->formats[i].width;
    unsigned h = st->alt_w && st->alt_h ? st->alt_h : st->formats[i].height;
    if (w > 1920 || h > 1440) {
        w = 1024;
        h = 768;
    }
    if (w < 32 || h < 32) {
        pthread_mutex_unlock(&st->lock);
        return -1;
    }
    st->out_w = (w + 1) & ~1u;
    st->out_h = (h + 1) & ~1u;
    st->out_pixfmt = 0x42475241;
    if (st->active_fmt_desc) {
        p_CFRelease(st->active_fmt_desc);
        st->active_fmt_desc = NULL;
    }
    st->frame_count = 0;
    __atomic_store_n(&st->pending_still, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&st->pending_af, !st->channel, __ATOMIC_RELEASE);
    d10_stop_torch_child(st);
    if (st->child > 1)
        reap_child(&st->child, &st->fd, 0);
    if (st->child > 1 || st->torch_child > 1) {
        pthread_mutex_unlock(&st->lock);
        return -1;
    }
    __atomic_store_n(&st->pending_torch, !st->channel &&
                     __atomic_load_n(&st->torch_milli, __ATOMIC_ACQUIRE) > 0, __ATOMIC_RELEASE);
    int err = spawn_h9(&st->child, &st->fd, st->channel ? "1" : "0", "ios6", true);
    h6log("[D10] camera %u spawn rc=%d\n", st->channel, err);
    if (err) {
        pthread_mutex_unlock(&st->lock);
        return -1;
    }
    st->running = 1;
    if (pthread_create(&st->thread, NULL, pump, st)) {
        st->running = 0;
        reap_child(&st->child, &st->fd, 50);
        pthread_mutex_unlock(&st->lock);
        return -1;
    }
    pthread_mutex_unlock(&st->lock);
    if (p_kFigCaptureStreamNotification_StreamStarted)
        p_CMNotificationCenterPostNotification(p_FigCaptureDeviceGetNotificationCenter(),
                                               *p_kFigCaptureStreamNotification_StreamStarted, ref,
                                               NULL);
    return 0;
}
static OSStatus h6_stream_stop(FigCaptureStreamRef ref) {
    H6Stream *st = p_CMBaseObjectGetDerivedStorage(ref);
    if (!st)
        return 0;
    pthread_mutex_lock(&st->lock);
    if (!st->running) {
        reap_child(&st->child, &st->fd, 0);
        pthread_mutex_unlock(&st->lock);
        return 0;
    }
    st->running = 0;
    shutdown(st->fd, 2);
    pthread_join(st->thread, NULL);
    reap_child(&st->child, &st->fd, 50);
    p_CMBufferQueueReset(st->preview_queue);
    p_CMBufferQueueReset(st->still_queue);
    pthread_mutex_unlock(&st->lock);
    if (p_kFigCaptureStreamNotification_StreamStopped)
        p_CMNotificationCenterPostNotification(p_FigCaptureDeviceGetNotificationCenter(),
                                               *p_kFigCaptureStreamNotification_StreamStopped, ref,
                                               NULL);
    return 0;
}
