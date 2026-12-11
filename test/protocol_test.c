#define _POSIX_C_SOURCE 200809L
#include "protocol.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static void *slow_header(void *arg) {
    int fd=*(int *)arg;
    uint8_t prefix[]={0x50,0x43,ACK,0};
    struct timespec pause={0,850000000};
    for (size_t i=0; i<sizeof prefix; i++) {
        nanosleep(&pause,NULL);
        if (send(fd,prefix+i,1,MSG_NOSIGNAL)!=1) break;
    }
    return NULL;
}
int main(void) {
    assert(canvas_crc32("123456789",9)==0xcbf43926);
    int pair[2];
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0);
    uint8_t canvas[SIDE][SIDE], before[SIDE][SIDE];
    memset(before,BLUE,sizeof before);
    memcpy(canvas,before,sizeof canvas);
    packet_t error={.opcode=ERROR,.status=PARAM_ERROR};
    assert(send_packet(pair[1],&error)==0);
    assert(send_get_canvas(pair[0],canvas)==REJECTED);
    assert(canvas_last_status()==PARAM_ERROR);
    assert(!memcmp(canvas,before,sizeof canvas));
    packet_t req;
    assert(recv_packet(pair[1],&req)==0 && req.opcode==GET_CANVAS);
    uint8_t reason;
    packet_t invalid={.opcode=SET_PIXEL,.length=3,.body={100,0,1}};
    assert(send_packet(pair[0],&invalid)==0);
    assert(recv_request(pair[1],&req,&reason)==REJECTED && reason==PARAM_ERROR);
    uint8_t bad_crc[HEADER_SIZE]={0x50,0x43,GET_CANVAS};
    assert(write(pair[0],bad_crc,sizeof bad_crc)==sizeof bad_crc);
    assert(recv_request(pair[1],&req,&reason)==REJECTED && reason==CRC_ERROR);
    bad_crc[0]=0;
    assert(write(pair[0],bad_crc,sizeof bad_crc)==sizeof bad_crc);
    assert(recv_request(pair[1],&req,&reason)==BAD_FRAME);
    bad_crc[0]=0x50;
    bad_crc[4]=1;
    assert(write(pair[0],bad_crc,sizeof bad_crc)==sizeof bad_crc);
    assert(recv_request(pair[1],&req,&reason)==BAD_FRAME);
    puts("PASS server request validation: coordinates, CRC, magic, length");
    pthread_t thread;
    assert(pthread_create(&thread,NULL,slow_header,&pair[1])==0);
    struct timespec a,b;
    clock_gettime(CLOCK_MONOTONIC,&a);
    assert(send_get_canvas(pair[0],canvas)==TIMEOUT);
    clock_gettime(CLOCK_MONOTONIC,&b);
    double elapsed=b.tv_sec-a.tv_sec+(b.tv_nsec-a.tv_nsec)/1e9;
    assert(elapsed>=2.95 && elapsed<3.8 && !memcmp(canvas,before,sizeof canvas));
    close(pair[0]);
    pthread_join(thread,NULL);
    close(pair[1]);
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0);
    close(pair[1]);
    assert(send_set_pixel(pair[0],0,0,RED)==CLOSED);
    close(pair[0]);
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0);
    assert(send_get_canvas(pair[0],canvas)==TIMEOUT);
    assert(!memcmp(before,canvas,sizeof before));
    close(pair[0]);
    close(pair[1]);
    puts("PASS CRC32, ERROR status, atomic canvas read, silent peer, closed peer/SIGPIPE");
    printf("PASS shared deadline with partial reply: %.3f s\n",elapsed);
    return 0;
}
