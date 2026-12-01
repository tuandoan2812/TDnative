// Run the shell tool's decoder protocol in the app's dedicated decoder process.
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

struct decoder {
    const char *title, *modules, *log, *romfs, *state, *capture;
    int socket;
};

static void *capture_lifetime(void *data) {
    const struct decoder *job = data;
    unsigned char unused;
    ssize_t received;
    do { received = recv(job->socket, &unused, 1, 0); } while (received < 0 && errno == EINTR);
    _exit(0);
}

static void *serve(void *data) {
    const struct decoder *job = data;
    if (!job->capture) {
        unsigned char first;
        // Wait for a decoder request before loading guest code. Peek leaves its header intact.
        ssize_t received;
        do { received = recv(job->socket, &first, 1, MSG_PEEK); } while (received < 0 && errno == EINTR);
        if (received != 1) return NULL;
    }

    int log = open(job->log, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (log < 0 || dup2(log, STDERR_FILENO) < 0)
        _exit(1);
    if (job->capture) {
        char save[1024];
        if (snprintf(save, sizeof save, "%s/save", job->state) >= (int)sizeof save ||
            dup2(log, STDOUT_FILENO) < 0 || chdir(job->state) != 0 ||
            setenv("DM_ROMFS", job->romfs, 1) || setenv("DM_SAVE", save, 1) ||
            setenv("DM_ROOT", job->state, 1) || setenv("DM_TEMP", job->state, 1) ||
            setenv("DM_GLSLC_CAPTURE", job->capture, 1) || setenv("DM_VK_LAYER", "0", 1) ||
            setenv("DM_AUDIO", "0", 1) || setenv("DM_AUDIO_VOLUME", "0", 1))
            _exit(1);
        pthread_t lifetime;
        if (pthread_create(&lifetime, NULL, capture_lifetime, data) != 0) _exit(1);
        pthread_detach(lifetime);
    } else {
        if (dup2(job->socket, STDIN_FILENO) < 0 || dup2(job->socket, STDOUT_FILENO) < 0 ||
            setenv("DM_OODLE_SERVE", "1", 1) != 0) _exit(1);
    }
    close(log);
    char library[sizeof("libnxhost_0123456789ABCDEF.so")];
    snprintf(library, sizeof library, "libnxhost_%s.so", job->title);
    void *host = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    int (*entry)(int, char **) = host ? dlsym(host, "nxhost_main") : NULL;
    if (!entry) {
        fprintf(stderr, "[RED] could not load the Android game host: %s\n", dlerror());
        _exit(1);
    }

    char *args[] = {"nxpack_decoder", (char *)job->modules, NULL};
    _exit(entry(2, args));
}

JNIEXPORT void JNICALL Java_dev_nxnative_android_PackDecoderService_serve0(
        JNIEnv *env, jclass type, jbyteArray title, jbyteArray modules, jbyteArray log, jint socket,
        jbyteArray romfs, jbyteArray state, jbyteArray capture) {
    (void)type;
    struct decoder job = {
        .title = (const char *)(*env)->GetByteArrayElements(env, title, NULL),
        .modules = (const char *)(*env)->GetByteArrayElements(env, modules, NULL),
        .log = (const char *)(*env)->GetByteArrayElements(env, log, NULL),
        .romfs = romfs ? (const char *)(*env)->GetByteArrayElements(env, romfs, NULL) : NULL,
        .state = state ? (const char *)(*env)->GetByteArrayElements(env, state, NULL) : NULL,
        .capture = capture ? (const char *)(*env)->GetByteArrayElements(env, capture, NULL) : NULL,
        .socket = socket,
    };
    if (job.title && job.modules && job.log && (!capture || (job.romfs && job.state && job.capture))) {
        pthread_attr_t attr;
        if (pthread_attr_init(&attr) == 0) {
            pthread_t thread;
            if (pthread_attr_setstacksize(&attr, 8u << 20) == 0 &&
                pthread_create(&thread, &attr, serve, &job) == 0)
                pthread_join(thread, NULL);
            pthread_attr_destroy(&attr);
        }
    }
    if (job.title) (*env)->ReleaseByteArrayElements(env, title, (jbyte *)job.title, JNI_ABORT);
    if (job.modules) (*env)->ReleaseByteArrayElements(env, modules, (jbyte *)job.modules, JNI_ABORT);
    if (job.log) (*env)->ReleaseByteArrayElements(env, log, (jbyte *)job.log, JNI_ABORT);
    if (job.romfs) (*env)->ReleaseByteArrayElements(env, romfs, (jbyte *)job.romfs, JNI_ABORT);
    if (job.state) (*env)->ReleaseByteArrayElements(env, state, (jbyte *)job.state, JNI_ABORT);
    if (job.capture) (*env)->ReleaseByteArrayElements(env, capture, (jbyte *)job.capture, JNI_ABORT);
}
