#define _POSIX_C_SOURCE 200809L
#include "protocol.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static _Thread_local uint8_t last_status;
uint8_t canvas_last_status(void) { return last_status; }

static uint32_t update(uint32_t crc, const uint8_t *p, size_t n) {
    while (n--) {
        crc ^= *p++;
        for (int bit=0; bit<8; bit++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return crc;
}
uint32_t canvas_crc32(const void *p, size_t n) { return ~update(UINT32_MAX,p,n); }

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (int64_t)t.tv_sec*1000 + t.tv_nsec/1000000;
}
static int ready(int fd, short event, int64_t end) {
    if (fd < 0) return IO_ERROR;
    struct pollfd p={fd,event,0};
    for (;;) {
        int remaining=(int)(end-now_ms());
        if (remaining<=0) return TIMEOUT;
        int rc=poll(&p,1,remaining);
        if (rc>0) return now_ms()<end ? 0 : TIMEOUT;
        if (rc==0) return TIMEOUT;
        if (errno!=EINTR) return IO_ERROR;
    }
}
int connect_server(const char *ip, int port) {
    struct sockaddr_in addr={.sin_family=AF_INET};
    if (!ip || port<1 || port>65535 || inet_pton(AF_INET,ip,&addr.sin_addr)!=1)
        return IO_ERROR;
    addr.sin_port=htons((uint16_t)port);
    int64_t end=now_ms()+TIMEOUT_MS;
    int fd=socket(AF_INET,SOCK_STREAM,0);
    if (fd<0) return IO_ERROR;
    int rc=IO_ERROR, flags=fcntl(fd,F_GETFL);
    if (flags>=0 && fcntl(fd,F_SETFL,flags|O_NONBLOCK)==0) {
        if (connect(fd,(struct sockaddr *)&addr,sizeof addr)==0) return fd;
        if (errno==EINPROGRESS || errno==EINTR) {
            rc=ready(fd,POLLOUT,end);
            if (!rc) {
                int err;
                socklen_t len=sizeof err;
                if (getsockopt(fd,SOL_SOCKET,SO_ERROR,&err,&len)==0 && !err) return fd;
                rc=IO_ERROR;
            }
        }
    }
    close(fd);
    return rc;
}
void disconnect_server(int fd) { if (fd>=0) close(fd); }

static int transfer(int fd, uint8_t *buf, size_t n, int writing, int64_t end) {
    while (n) {
        int rc=ready(fd,writing ? POLLOUT : POLLIN,end);
        if (rc) return rc;
        ssize_t k=writing ? send(fd,buf,n,MSG_NOSIGNAL|MSG_DONTWAIT)
                          : recv(fd,buf,n,MSG_DONTWAIT);
        if (k<0) {
            if (errno==EINTR || errno==EAGAIN || errno==EWOULDBLOCK) continue;
            return errno==EPIPE || errno==ECONNRESET ? CLOSED : IO_ERROR;
        }
        if (!k) return CLOSED;
        buf+=k;
        n-=(size_t)k;
    }
    return now_ms()<end ? 0 : TIMEOUT;
}
static void put32(uint8_t *p, uint32_t v) {
    v=htonl(v);
    memcpy(p,&v,4);
}
static uint32_t get32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v,p,4);
    return ntohl(v);
}
static int transmit(int fd, const packet_t *p, int64_t end) {
    if (!p || p->length>CANVAS_SIZE) return BAD_FRAME;
    uint8_t wire[HEADER_SIZE+CANVAS_SIZE]={MAGIC>>8,MAGIC&255,p->opcode,p->status};
    put32(wire+4,p->length);
    memcpy(wire+HEADER_SIZE,p->body,p->length);
    put32(wire+8,~update(update(UINT32_MAX,wire,8),p->body,p->length));
    return transfer(fd,wire,HEADER_SIZE+p->length,1,end);
}
static int receive(int fd, packet_t *p, uint8_t *reason, int64_t end) {
    uint8_t h[HEADER_SIZE];
    int rc=transfer(fd,h,sizeof h,0,end);
    if (rc) return rc;
    if (h[0]!=(MAGIC>>8) || h[1]!=(MAGIC&255) || get32(h+4)>CANVAS_SIZE)
        return BAD_FRAME;
    p->opcode=h[2];
    p->status=h[3];
    p->length=get32(h+4);
    rc=transfer(fd,p->body,p->length,0,end);
    if (rc) return rc;
    if (get32(h+8)!=~update(update(UINT32_MAX,h,8),p->body,p->length)) {
        *reason=CRC_ERROR;
        return BAD_FRAME;
    }
    return 0;
}
int send_packet(int fd, const packet_t *p) { return transmit(fd,p,now_ms()+TIMEOUT_MS); }
int recv_packet(int fd, packet_t *p) {
    uint8_t reason=0;
    return p ? receive(fd,p,&reason,now_ms()+TIMEOUT_MS) : BAD_FRAME;
}
int recv_request(int fd, packet_t *p, uint8_t *status) {
    if (!p || !status) return BAD_FRAME;
    *status=OK;
    int rc=receive(fd,p,status,now_ms()+TIMEOUT_MS);
    if (rc) return *status==CRC_ERROR ? REJECTED : rc;
    if (p->status==OK) {
        if (p->opcode==GET_CANVAS && !p->length) return 0;
        if (p->opcode==SET_PIXEL && p->length==3 && p->body[0]<SIDE &&
            p->body[1]<SIDE && p->body[2]<=PURPLE) return 0;
    }
    *status=PARAM_ERROR;
    return REJECTED;
}
static int exchange(int fd, packet_t *p, unsigned expected) {
    int64_t end=now_ms()+TIMEOUT_MS;
    uint8_t reason=0;
    last_status=OK;
    int rc=transmit(fd,p,end);
    if (!rc) rc=receive(fd,p,&reason,end);
    if (rc) return rc;
    if (p->opcode==ERROR && !p->length && (p->status==CRC_ERROR || p->status==PARAM_ERROR)) {
        last_status=p->status;
        return REJECTED;
    }
    return p->opcode==ACK && !p->status && p->length==expected ? 0 : BAD_FRAME;
}
int send_set_pixel(int fd, uint8_t x, uint8_t y, uint8_t color) {
    if (x>=SIDE || y>=SIDE || color>PURPLE) return BAD_FRAME;
    packet_t p={.opcode=SET_PIXEL,.length=3,.body={x,y,color}};
    return exchange(fd,&p,0);
}
int send_get_canvas(int fd, uint8_t canvas[SIDE][SIDE]) {
    if (!canvas) return BAD_FRAME;
    packet_t p={.opcode=GET_CANVAS};
    int rc=exchange(fd,&p,CANVAS_SIZE);
    if (rc) return rc;
    for (unsigned i=0; i<CANVAS_SIZE; i++) if (p.body[i]>PURPLE) return BAD_FRAME;
    memcpy(canvas,p.body,CANVAS_SIZE);
    return 0;
}
