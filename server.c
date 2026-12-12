#define _GNU_SOURCE
#include "protocol.h"
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
    pthread_mutex_t lock;
    uint8_t pixels[SIDE][SIDE];
} board_t;

static int init_lock(board_t *board)
{
    pthread_mutexattr_t attr;
    int rc = pthread_mutexattr_init(&attr);
    if (rc) return rc;
    rc = pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
    if (!rc) rc = pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
    if (!rc) rc = pthread_mutex_init(&board->lock, &attr);
    pthread_mutexattr_destroy(&attr);
    return rc;
}

static int apply(board_t *board, const packet_t *req, packet_t *reply)
{
    int rc = pthread_mutex_lock(&board->lock);
    // A writer changes just one byte. Either the old or new color is valid.
    if (rc == EOWNERDEAD) rc = pthread_mutex_consistent(&board->lock);
    if (rc) {
        fprintf(stderr, "canvas lock: %s\n", strerror(rc));
        return -1;
    }
    if (req->opcode == SET_PIXEL) {
        board->pixels[req->body[1]][req->body[0]] = req->body[2];
    } else {
        memcpy(reply->body, board->pixels, CANVAS_SIZE);
        reply->length = CANVAS_SIZE;
    }
    return pthread_mutex_unlock(&board->lock);
}

static void serve(int client, int shutdown_fd, board_t *board)
{
    // The parent owns the only pipe writer. EOF wakes all idle children.
    struct pollfd fds[] = {{client, POLLIN, 0}, {shutdown_fd, POLLIN, 0}};
    for (;;) {
        int n = poll(fds, 2, -1);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || fds[1].revents || !(fds[0].revents & POLLIN)) return;

        packet_t req, reply = {.opcode = ACK};
        uint8_t status;
        int rc = recv_request(client, &req, &status);
        if (rc == REJECTED) {
            reply.opcode = ERROR;
            reply.status = status;
        } else if (rc != 0 || apply(board, &req, &reply) != 0) {
            return;
        }
        if (send_packet(client, &reply) != 0) return;
    }
}

static void reap(int blocking)
{
    for (;;) {
        pid_t pid = waitpid(-1, NULL, blocking ? 0 : WNOHANG);
        if (pid < 0 && errno == EINTR) continue;
        if (pid <= 0) break;
        printf("reaped child=%ld\n", (long)pid);
    }
}

static int dispatch(int listener, int signals, int stop[2], board_t *board)
{
    struct pollfd fds[] = {{signals, POLLIN, 0}, {listener, POLLIN, 0}};
    for (;;) {
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            perror("poll");
            return 1;
        }
        if (fds[0].revents) {
            struct signalfd_siginfo info;
            if (read(signals, &info, sizeof info) != sizeof info) {
                perror("signalfd read");
                return 1;
            }
            if (info.ssi_signo != SIGCHLD) return 0;
            reap(0);
            continue;
        }
        int client = accept(listener, NULL, NULL);
        if (client < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == ECONNABORTED) continue;
            perror("accept");
            return 1;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close(stop[1]);
            close(listener);
            close(signals);
            // Give the accept loop CPU time during bursts on a single core.
            errno = 0;
            if (nice(15) == -1 && errno) perror("nice");
            serve(client, stop[0], board);
            close(client);
            close(stop[0]);
            _exit(0);
        }
        if (pid < 0) perror("fork");
        else printf("connected child=%ld\n", (long)pid);
        close(client);
    }
}

int main(int argc, char **argv)
{
    char *end;
    long port = argc > 1 ? strtol(argv[1], &end, 10) : 8888;
    if (argc > 2 || port < 1 || port > 65535 || (argc > 1 && *end)) {
        fprintf(stderr, "Usage: %s [port 1-65535]\n", argv[0]);
        return 2;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGCHLD);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0) {
        perror("sigprocmask");
        return 1;
    }
    int signals = signalfd(-1, &mask, 0);
    int stop[2];
    int listener = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    int yes = 1;
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(port),
                               .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (signals < 0 || listener < 0 || pipe(stop) < 0 ||
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes) < 0 ||
        bind(listener, (struct sockaddr *)&addr, sizeof addr) < 0 ||
        listen(listener, 256) < 0) {
        perror("server setup");
        return 1;
    }
    board_t *board = mmap(NULL, sizeof *board, PROT_READ | PROT_WRITE,
                          MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (board == MAP_FAILED) {
        perror("mmap");
        return 1;
    }
    // Anonymous mappings start at zero (WHITE).
    int rc = init_lock(board);
    if (rc) {
        fprintf(stderr, "mutex init: %s\n", strerror(rc));
        return 1;
    }
    printf("listening port=%ld parent=%ld\n", port, (long)getpid());
    rc = dispatch(listener, signals, stop, board);
    close(listener);
    close(stop[1]);
    close(stop[0]);
    close(signals);
    reap(1);
    pthread_mutex_destroy(&board->lock);
    munmap(board, sizeof *board);
    puts("shutdown complete");
    return rc;
}
