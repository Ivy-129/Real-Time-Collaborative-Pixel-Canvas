#define _POSIX_C_SOURCE 200809L
#include "network.h"
#include "protocol.h"
#include <pthread.h>
#include <string.h>
#include <time.h>

_Static_assert((int)CANVAS_SIDE == (int)SIDE, "Canvas dimensions must match");
enum { QUEUE_SIZE = CANVAS_SIZE, POLL_MS = 200, RETRY_MS = 2000 };
struct Pixel { uint8_t x, y, color; };

static struct {
    pthread_mutex_t lock;
    pthread_t thread;
    const char *ip;
    int port;
    bool stop;
    enum Connection status;
    const char *notice;
    uint8_t pixels[SIDE][SIDE];
    struct Pixel queue[QUEUE_SIZE];
    unsigned head, count;
} net = { .lock = PTHREAD_MUTEX_INITIALIZER };

static int64_t now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void *network_loop(void *unused)
{
    (void)unused;
    int fd = -1;
    int64_t deadline = 0;
    uint8_t canvas[SIDE][SIDE];
    const struct timespec idle = { .tv_nsec = 10000000 };
    for (;;) {
        const int64_t now = now_ms();
        pthread_mutex_lock(&net.lock);
        const bool stop = net.stop;
        const bool poll_canvas = now >= deadline;
        const bool send_pixel = fd >= 0 && !poll_canvas && net.count > 0;
        struct Pixel pixel = {0};
        if (send_pixel) {
            pixel = net.queue[net.head];
            net.head = (net.head + 1) % QUEUE_SIZE;
            --net.count;
        }
        pthread_mutex_unlock(&net.lock);
        if (stop) break;
        if (!poll_canvas && !send_pixel) {
            nanosleep(&idle, NULL);
            continue;
        }

        int result = 0;
        if (fd < 0) {
            fd = connect_server(net.ip, net.port);
            if (fd < 0) result = fd;
        }
        if (result == 0) {
            result = send_pixel ? send_set_pixel(fd, pixel.x, pixel.y, pixel.color)
                                : send_get_canvas(fd, canvas);
        }

        pthread_mutex_lock(&net.lock);
        if (result == 0 && send_pixel) {
            net.pixels[pixel.y][pixel.x] = pixel.color;
        } else if (result == 0) {
            memcpy(net.pixels, canvas, sizeof canvas);
            if (net.status != CONNECTED) net.notice = NULL;
            net.status = CONNECTED;
            deadline = now_ms() + POLL_MS;
        } else if (result == REJECTED && send_pixel) {
            net.notice = "Server rejected a pixel";
        } else {
            // A lost reply leaves the write outcome unknown. Drop pending
            // edits and reload the authoritative canvas after reconnecting.
            disconnect_server(fd);
            fd = -1;
            net.head = net.count = 0;
            net.status = RECONNECTING;
            net.notice = result == TIMEOUT ? "Connection timed out" : NULL;
            deadline = now_ms() + RETRY_MS;
        }
        pthread_mutex_unlock(&net.lock);
    }
    disconnect_server(fd);
    return NULL;
}

bool network_start(const char *ip, int port)
{
    net.ip = ip;
    net.port = port;
    net.status = CONNECTING;
    return pthread_create(&net.thread, NULL, network_loop, NULL) == 0;
}

void network_stop(void)
{
    pthread_mutex_lock(&net.lock);
    net.stop = true;
    pthread_mutex_unlock(&net.lock);
    pthread_join(net.thread, NULL);
}

enum Connection network_snapshot(uint8_t pixels[CANVAS_SIDE][CANVAS_SIDE], const char **notice)
{
    pthread_mutex_lock(&net.lock);
    memcpy(pixels, net.pixels, sizeof net.pixels);
    *notice = net.notice;
    const enum Connection status = net.status;
    pthread_mutex_unlock(&net.lock);
    return status;
}

void network_paint(uint8_t x, uint8_t y, uint8_t color)
{
    pthread_mutex_lock(&net.lock);
    if (net.status == CONNECTED) {
        if (net.count < QUEUE_SIZE) {
            net.queue[(net.head + net.count++) % QUEUE_SIZE] = (struct Pixel){x, y, color};
            net.notice = NULL;
        } else {
            net.notice = "Drawing queue full";
        }
    }
    pthread_mutex_unlock(&net.lock);
}
