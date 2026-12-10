#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t book_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t book_version = 0;
static int bad;
static long pause_us = 2000, period_us = 10000;

static void sleep_us(long us) {
    struct timespec ts = {us/1000000, (us%1000000)*1000};
    while (nanosleep(&ts, &ts) && errno == EINTR) {}
}

/* Simulated slow snapshot preparation, independent of the shared order book. */
__attribute__((noinline)) static void prepare_snapshot(void) { sleep_us(pause_us); }

/* BUG: slow preparation is performed while holding the request-path mutex.
   FIX: prepare outside the lock, then publish under the lock. */
__attribute__((noinline)) static void *maintenance_thread(void *unused) {
    (void)unused;
    for (;;) {
        sleep_us(period_us-pause_us);
        if (bad) {
            pthread_mutex_lock(&book_lock);
            prepare_snapshot();
            ++book_version;
            pthread_mutex_unlock(&book_lock);
        } else {
            prepare_snapshot();
            pthread_mutex_lock(&book_lock);
            ++book_version;
            pthread_mutex_unlock(&book_lock);
        }
    }
    return NULL;
}

__attribute__((noinline)) static uint64_t process_request(uint64_t id) {
    pthread_mutex_lock(&book_lock);
    /* Use the shared state; response returns the ID and observed version. */
    uint64_t version = book_version;
    pthread_mutex_unlock(&book_lock);
    (void)id;
    return version;
}

static int transfer(int fd, void *buf, size_t n, int send_data) {
    size_t offset = 0;
    while (offset < n) {
        ssize_t rc = send_data ? send(fd,(char*)buf+offset,n-offset,0)
                               : recv(fd,(char*)buf+offset,n-offset,0);
        if (rc < 0 && errno == EINTR) continue;
        if (rc <= 0) return -1;
        offset += (size_t)rc;
    }
    return 0;
}

static long number(const char *s, long min, long max) {
    char *end;
    errno = 0;
    long x = strtol(s,&end,10);
    return errno || !*s || *end || x < min || x > max ? -1 : x;
}

int main(int argc, char **argv) {
    if (argc < 2 || argc > 5 || (strcmp(argv[1],"bad") && strcmp(argv[1],"good"))) {
        fprintf(stderr,"Usage: %s bad|good [port] [pause_us] [period_us]\n",argv[0]); return 2;
    }
    bad = !strcmp(argv[1],"bad");
    long port = argc > 2 ? number(argv[2],1024,65535) : 19090;
    if (argc > 3) pause_us = number(argv[3],1,1000000);
    if (argc > 4) period_us = number(argv[4],2,2000000);
    if (port < 0 || pause_us < 0 || period_us <= pause_us) {
        fputs("Invalid port or maintenance timing\n",stderr); return 2;
    }
    signal(SIGPIPE,SIG_IGN);
    int listener = socket(AF_INET,SOCK_STREAM,0), one = 1;
    if (listener < 0) { perror("socket"); return 1; }
    setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));
    struct sockaddr_in address = {.sin_family=AF_INET,.sin_port=htons((uint16_t)port)};
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener,(struct sockaddr*)&address,sizeof(address)) || listen(listener,16)) {
        perror("bind/listen"); close(listener); return 1;
    }
    pthread_t maintenance;
    int rc = pthread_create(&maintenance,NULL,maintenance_thread,NULL);
    if (rc) { fprintf(stderr,"pthread_create: %s\n",strerror(rc)); close(listener); return 1; }
    printf("READY mode=%s port=%ld pause_us=%ld period_us=%ld\n",argv[1],port,pause_us,period_us);
    fflush(stdout);
    for (;;) {
        int fd = accept(listener,NULL,NULL);
        if (fd < 0) { if (errno == EINTR) continue; perror("accept"); return 1; }
        if (setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one))) {
            perror("TCP_NODELAY"); close(fd); continue;
        }
        uint64_t request, response[2];
        while (!transfer(fd,&request,sizeof(request),0)) {
            /* Local training protocol: native little-endian x86-64 integers. */
            response[0] = request;
            response[1] = process_request(request);
            if (transfer(fd,response,sizeof(response),1)) break;
        }
        close(fd);
    }
}
