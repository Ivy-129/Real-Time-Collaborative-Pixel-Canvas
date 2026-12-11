#define _POSIX_C_SOURCE 200809L
#include "protocol.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    int y, connected, count, error;
    double latency[SIDE], last_ack;
} worker_t;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate=PTHREAD_COND_INITIALIZER;
static int ready_count, started, aborted, port;
static const char *ip;
static double seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec+t.tv_nsec/1e9;
}
static void *paint(void *arg) {
    worker_t *w=arg;
    int fd=connect_server(ip,port);
    pthread_mutex_lock(&lock);
    if (fd<0) { w->error=fd; aborted=1; }
    else w->connected=1;
    ready_count++;
    pthread_cond_broadcast(&gate);
    while (!started && !aborted) pthread_cond_wait(&gate,&lock);
    int run=!aborted;
    pthread_mutex_unlock(&lock);
    if (run) {
        for (int x=0; x<SIDE; x++) {
            double begin=seconds();
            w->error=send_set_pixel(fd,x,w->y,(x+w->y)%8);
            if (w->error) break;
            w->last_ack=seconds();
            w->latency[w->count++]=(w->last_ack-begin)*1000;
        }
    }
    disconnect_server(fd);
    return NULL;
}
static int compare(const void *a, const void *b) {
    double x=*(const double *)a, y=*(const double *)b;
    return (x>y)-(x<y);
}
static int number(const char *s, int max) {
    char *end;
    long value=strtol(s,&end,10);
    return *s && !*end && value>=1 && value<=max ? (int)value : 0;
}
int main(int argc, char **argv) {
    int n;
    if (argc!=4 || !(port=number(argv[2],65535)) || !(n=number(argv[3],SIDE))) {
        fprintf(stderr,"Usage: stress_test IPv4 port threads(1..100)\n");
        return 2;
    }
    ip=argv[1];
    worker_t workers[SIDE]={0};
    pthread_t threads[SIDE];
    int made=0, failures=0, timeouts=0;
    for (; made<n; made++) {
        workers[made].y=made;
        if (pthread_create(&threads[made],NULL,paint,&workers[made])) break;
    }
    pthread_mutex_lock(&lock);
    if (made!=n) { aborted=1; failures++; }
    while (ready_count<n && !aborted) pthread_cond_wait(&gate,&lock);
    double start=seconds(), end=start;
    started=1;
    pthread_cond_broadcast(&gate);
    pthread_mutex_unlock(&lock);

    double samples[CANVAS_SIZE];
    int connections=0, count=0;
    for (int i=0; i<made; i++) {
        pthread_join(threads[i],NULL);
        worker_t *w=&workers[i];
        connections+=w->connected;
        failures+=(w->error!=0);
        timeouts+=(w->error==TIMEOUT);
        memcpy(samples+count,w->latency,w->count*sizeof(double));
        count+=w->count;
        if (w->last_ack>end) end=w->last_ack;
    }
    int mismatches=-1;
    if (count==n*SIDE) {
        uint8_t canvas[SIDE][SIDE];
        int fd=connect_server(ip,port);
        int rc=fd<0 ? fd : send_get_canvas(fd,canvas);
        disconnect_server(fd);
        if (rc) { failures++; timeouts+=(rc==TIMEOUT); }
        else {
            mismatches=0;
            for (int y=0; y<n; y++)
                for (int x=0; x<SIDE; x++) mismatches+=canvas[y][x]!=(x+y)%8;
        }
    }
    printf("connections=%d/%d ack=%d/%d failures=%d timeouts=%d ",
           connections,n,count,n*SIDE,failures,timeouts);
    if (mismatches<0) puts("mismatches=unverified");
    else printf("mismatches=%d\n",mismatches);
    if (count && end>start) {
        qsort(samples,count,sizeof(double),compare);
        printf("elapsed=%.4f s throughput=%.1f writes/s p50=%.3f ms p95=%.3f ms\n",
               end-start,count/(end-start),samples[(count+1)/2-1],samples[(95*count+99)/100-1]);
    }
    return failures || mismatches!=0 || count!=n*SIDE;
}
