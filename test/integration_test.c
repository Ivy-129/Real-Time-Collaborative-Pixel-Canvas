#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { SIDE = 100, PIXELS = SIDE * SIDE, HEADER = 12 };
enum { SET = 1, GET, ACK, ERROR };
enum { BAD_CRC = 1, BAD_ARGUMENT };

struct packet {
    uint8_t op, status;
    uint32_t length;
    uint8_t body[PIXELS];
    bool valid;
};

static void pause_briefly(void)
{
    const struct timespec delay = {0, 20000000};
    nanosleep(&delay, NULL);
}

/* Independent wire implementation. This test does not link libcanvas.a. */
static uint32_t checksum(const uint8_t *header, const uint8_t *body, size_t length)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < 8 + length; ++i) {
        crc ^= i < 8 ? header[i] : body[i - 8];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = crc & 1 ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
    }
    return ~crc;
}

static size_t encode(uint8_t *out, uint8_t op, uint8_t status,
                     const uint8_t *body, uint32_t length)
{
    uint32_t field = htonl(length);
    out[0] = 0x50;
    out[1] = 0x43;
    out[2] = op;
    out[3] = status;
    memcpy(out + 4, &field, sizeof field);
    field = htonl(checksum(out, body, length));
    memcpy(out + 8, &field, sizeof field);
    if (length) memcpy(out + HEADER, body, length);
    return HEADER + length;
}

static bool transfer(int fd, uint8_t *data, size_t length, bool writing)
{
    while (length) {
        ssize_t n = writing ? send(fd, data, length, MSG_NOSIGNAL)
                            : recv(fd, data, length, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data += n;
        length -= (size_t)n;
    }
    return true;
}

static bool receive(int fd, struct packet *packet)
{
    uint8_t header[HEADER];
    uint32_t length, crc;
    if (!transfer(fd, header, sizeof header, false)) return false;
    memcpy(&length, header + 4, sizeof length);
    memcpy(&crc, header + 8, sizeof crc);
    packet->op = header[2];
    packet->status = header[3];
    packet->length = ntohl(length);
    if (header[0] != 0x50 || header[1] != 0x43 || packet->length > PIXELS ||
        !transfer(fd, packet->body, packet->length, false)) return false;
    packet->valid = ntohl(crc) == checksum(header, packet->body, packet->length);
    return true;
}

static bool send_frame(int fd, uint8_t op, uint8_t status,
                       const uint8_t *body, uint32_t length)
{
    uint8_t wire[HEADER + PIXELS];
    size_t size = encode(wire, op, status, body, length);
    return transfer(fd, wire, size, true);
}

static bool matches(int fd, struct packet *reply, uint8_t op,
                    uint8_t status, uint32_t length)
{
    return receive(fd, reply) && reply->valid && reply->op == op &&
           reply->status == status && reply->length == length;
}

static bool snapshot(int fd, struct packet *reply)
{
    return send_frame(fd, GET, 0, NULL, 0) && matches(fd, reply, ACK, 0, PIXELS);
}

static int connect_to(const struct sockaddr_in *address)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    const struct timeval timeout = {3, 0};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) == 0 &&
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout) == 0 &&
        connect(fd, (const struct sockaddr *)address, sizeof *address) == 0)
        return fd;
    close(fd);
    return -1;
}

static uint8_t board[PIXELS];
static pthread_mutex_t board_lock = PTHREAD_MUTEX_INITIALIZER;

static void *fixture_client(void *argument)
{
    int fd = *(int *)argument;
    free(argument);
    struct packet request;
    uint8_t copy[PIXELS];
    while (receive(fd, &request)) {
        uint8_t op = ACK, status = 0;
        uint32_t length = 0;
        if (!request.valid) {
            op = ERROR;
            status = BAD_CRC;
        } else if (request.op == SET && request.status == 0 && request.length == 3 &&
                   request.body[0] < SIDE && request.body[1] < SIDE && request.body[2] < 8) {
            pthread_mutex_lock(&board_lock);
            board[request.body[1] * SIDE + request.body[0]] = request.body[2];
            pthread_mutex_unlock(&board_lock);
        } else if (request.op == GET && request.status == 0 && request.length == 0) {
            pthread_mutex_lock(&board_lock);
            memcpy(copy, board, sizeof copy);
            pthread_mutex_unlock(&board_lock);
            length = sizeof copy;
        } else {
            op = ERROR;
            status = BAD_ARGUMENT;
        }
        if (!send_frame(fd, op, status, copy, length)) break;
    }
    close(fd);
    return NULL;
}

static void run_fixture(int listener)
{
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) ||
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED)) _exit(1);
    for (;;) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0 && errno == EINTR) continue;
        if (fd < 0) _exit(1);
        int *argument = malloc(sizeof *argument);
        if (!argument) _exit(1);
        *argument = fd;
        pthread_t thread;
        if (pthread_create(&thread, &attr, fixture_client, argument)) _exit(1);
    }
}

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
        goto cleanup; \
    } \
} while (0)

static bool probes(const struct sockaddr_in *address)
{
    bool ok = false;
    struct packet reply;
    uint8_t expected[PIXELS], wire[2 * HEADER + 3];
    int fd = connect_to(address);
    CHECK(fd >= 0 && snapshot(fd, &reply));
    memcpy(expected, reply.body, sizeof expected);
    uint8_t old = expected[0];
    expected[0] = (old + 1) % 8;
    const uint8_t pixel[] = {0, 0, expected[0]};
    size_t size = encode(wire, SET, 0, pixel, sizeof pixel);
    size += encode(wire + size, GET, 0, NULL, 0);
    CHECK(transfer(fd, wire, 3, true));
    pause_briefly();
    CHECK(transfer(fd, wire + 3, size - 3, true));
    CHECK(matches(fd, &reply, ACK, 0, 0));
    CHECK(matches(fd, &reply, ACK, 0, PIXELS));
    CHECK(memcmp(reply.body, expected, sizeof expected) == 0);

    const uint8_t revert[] = {0, 0, old};
    size = encode(wire, SET, 0, revert, sizeof revert);
    wire[8] ^= 1;
    CHECK(transfer(fd, wire, size, true) && matches(fd, &reply, ERROR, BAD_CRC, 0));
    CHECK(snapshot(fd, &reply) && memcmp(reply.body, expected, sizeof expected) == 0);

    const uint8_t outside[] = {100, 0, 3};
    CHECK(send_frame(fd, SET, 0, outside, sizeof outside));
    CHECK(matches(fd, &reply, ERROR, BAD_ARGUMENT, 0));
    CHECK(snapshot(fd, &reply) && memcmp(reply.body, expected, sizeof expected) == 0);
    puts("PASS split header, adjacent frames, single-pixel readback, CRC and bounds rejection");

    close(fd);
    fd = connect_to(address);
    CHECK(fd >= 0 && snapshot(fd, &reply));
    CHECK(memcmp(reply.body, expected, sizeof expected) == 0);
    puts("PASS disconnected, reconnected, retrieved matching full canvas");
    ok = true;
cleanup:
    if (fd >= 0) close(fd);
    return ok;
}

static bool wait_for_exit(pid_t *pid, int seconds)
{
    int status;
    for (int i = 0; i < 50 * seconds; ++i) {
        pid_t done = waitpid(*pid, &status, WNOHANG);
        if (done == *pid) {
            *pid = -1;
            return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }
        if (done < 0 && errno != EINTR) return false;
        pause_briefly();
    }
    return false;
}

static void stop_process(pid_t pid)
{
    if (pid <= 0) return;
    kill(-pid, SIGKILL);
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

static bool stress(const char *ip, const char *port)
{
    pid_t pid = fork();
    if (pid == 0) {
        if (setpgid(0, 0) < 0) _exit(1);
        execl("./stress_test", "stress_test", ip, port, "100", (char *)NULL);
        _exit(127);
    }
    if (pid < 0) return false;
    bool ok = wait_for_exit(&pid, 90);
    stop_process(pid);
    return ok;
}

static bool log_contains(FILE *log, const char *message)
{
    char path[64], line[256];
    snprintf(path, sizeof path, "/proc/self/fd/%d", fileno(log));
    // Open a separate file description so reads never move the server's write offset.
    FILE *reader = fopen(path, "r");
    if (!reader) return false;
    bool found = false;
    while (fgets(line, sizeof line, reader)) {
        if (strstr(line, message)) {
            found = true;
            break;
        }
    }
    fclose(reader);
    return found;
}

static bool server_started(FILE *log, const char *message)
{
    for (int i = 0; i < 250; ++i) {
        if (log_contains(log, message)) return true;
        pause_briefly();
    }
    return false;
}

static bool read_children(pid_t pid, long children[2])
{
    char path[128];
    snprintf(path, sizeof path, "/proc/%ld/task/%ld/children", (long)pid, (long)pid);
    FILE *file = fopen(path, "r");
    if (!file) return false;
    long extra;
    int count = fscanf(file, "%ld %ld %ld", &children[0], &children[1], &extra);
    fclose(file);
    return count == 2 && children[0] != children[1];
}

static bool child_gone(long pid)
{
    return kill((pid_t)pid, 0) < 0 && errno == ESRCH;
}

static bool parse_address(struct sockaddr_in *address, const char *ip, const char *port)
{
    char *end;
    long number = strtol(port, &end, 10);
    if (*end || number < 1 || number > 65535 ||
        inet_pton(AF_INET, ip, &address->sin_addr) != 1) return false;
    address->sin_port = htons((uint16_t)number);
    return true;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    bool managed = argc == 2 && strcmp(argv[1], "--check-server") == 0;
    bool external = argc == 4 && strcmp(argv[1], "--server") == 0;
    if (argc != 1 && !managed && !external) {
        fprintf(stderr, "Usage: %s [--check-server | --server IPv4 PORT]\n", argv[0]);
        return 2;
    }

    int result = 1, listener = -1, first = -1, second = -1;
    pid_t service = -1;
    FILE *log = NULL;
    long children[2];
    struct sockaddr_in address = {.sin_family = AF_INET,
                                  .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    char port[6];
    const char *ip = external ? argv[2] : "127.0.0.1";
    if (external) {
        CHECK(parse_address(&address, ip, argv[3]));
    } else {
        socklen_t length = sizeof address;
        listener = socket(AF_INET, SOCK_STREAM, 0);
        CHECK(listener >= 0);
        CHECK(bind(listener, (struct sockaddr *)&address, length) == 0);
        CHECK(getsockname(listener, (struct sockaddr *)&address, &length) == 0);
    }
    snprintf(port, sizeof port, "%u", (unsigned)ntohs(address.sin_port));

    if (managed) {
        close(listener);
        listener = -1;
        log = tmpfile();
        CHECK(log != NULL);
        service = fork();
        if (service == 0) {
            if (setpgid(0, 0) < 0 || dup2(fileno(log), STDOUT_FILENO) < 0) _exit(1);
            close(fileno(log));
            execl("./server", "server", port, (char *)NULL);
            _exit(127);
        }
        CHECK(service > 0);
        CHECK(server_started(log, "listening port="));

        struct packet reply;
        uint8_t empty[PIXELS] = {0};
        const uint8_t pixel[] = {99, 1, 7};
        first = connect_to(&address);
        second = connect_to(&address);
        CHECK(first >= 0 && second >= 0);
        CHECK(snapshot(first, &reply) && memcmp(reply.body, empty, sizeof empty) == 0);
        CHECK(snapshot(second, &reply) && memcmp(reply.body, empty, sizeof empty) == 0);
        CHECK(send_frame(first, SET, 0, pixel, sizeof pixel));
        CHECK(matches(first, &reply, ACK, 0, 0));
        CHECK(snapshot(second, &reply) && reply.body[199] == 7);
        CHECK(read_children(service, children));
        printf("PASS shared canvas across child PIDs %ld %ld\n", children[0], children[1]);
    } else if (!external) {
        CHECK(listen(listener, 256) == 0);
        service = fork();
        if (service == 0) {
            if (setpgid(0, 0) < 0) _exit(1);
            run_fixture(listener);
        }
        CHECK(service > 0);
        close(listener);
        listener = -1;
    }

    puts(external || managed ? "Target: team server" : "Target: independent loopback test fixture");
    CHECK(probes(&address));
    CHECK(stress(ip, port));

    if (managed) {
        struct packet reply;
        uint8_t partial[] = {0x50, 0x43, GET};
        const unsigned x = 99, y = 1;
        CHECK(snapshot(second, &reply) && reply.body[y * SIDE + x] == (x + y) % 8);
        CHECK(transfer(first, partial, sizeof partial, true));
        pause_briefly();
        CHECK(kill(service, SIGINT) == 0);
        CHECK(wait_for_exit(&service, 8));
        CHECK(child_gone(children[0]) && child_gone(children[1]));
        CHECK(log_contains(log, "shutdown complete"));
        puts("PASS SIGINT with idle and partial-frame clients, children reaped");
    }
    result = 0;

cleanup:
    if (first >= 0) close(first);
    if (second >= 0) close(second);
    if (listener >= 0) close(listener);
    stop_process(service);
    if (log) fclose(log);
    return result;
}

