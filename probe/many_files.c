#include <arpa/inet.h>
#include <curl/curl.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

static int listener;
static int last_socket;

static void *serve(void *unused) {
    (void)unused;
    for (;;) {
        char asked[2048];
        const char *answer = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
        int connection = accept(listener, NULL, NULL);
        if (connection < 0) return NULL;
        recv(connection, asked, sizeof asked, 0);
        send(connection, answer, strlen(answer), 0);
        close(connection);
    }
}

static int open_socket(void *context, curlsocktype purpose, struct curl_sockaddr *resolved) {
    (void)context;
    (void)purpose;
    last_socket = socket(resolved->family, resolved->socktype, resolved->protocol);
    return last_socket;
}

static size_t drop(char *bytes, size_t size, size_t count, void *context) {
    (void)bytes;
    (void)context;
    return size * count;
}

int main(void) {
    struct rlimit files;
    struct sockaddr_in address = {0};
    socklen_t length = sizeof address;
    pthread_t thread;
    char url[64];
    int wanted[] = {100, 900, 1010, 1016, 1020, 1023, 1024, 1030, 1500, 3000};
    getrlimit(RLIMIT_NOFILE, &files);
    printf("%s\nlimit %llu of %llu\n", curl_version(), (unsigned long long)files.rlim_cur, (unsigned long long)files.rlim_max);
    files.rlim_cur = 4096;
    printf("setrlimit %d\n", setrlimit(RLIMIT_NOFILE, &files));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    listener = socket(AF_INET, SOCK_STREAM, 0);
    bind(listener, (struct sockaddr *)&address, sizeof address);
    listen(listener, 16);
    getsockname(listener, (struct sockaddr *)&address, &length);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/", ntohs(address.sin_port));
    pthread_create(&thread, NULL, serve, NULL);
    for (size_t index = 0; index < sizeof wanted / sizeof wanted[0]; index++) {
        int held = open("/dev/null", O_RDONLY);
        while (held < wanted[index]) held = open("/dev/null", O_RDONLY);
        CURL *easy = curl_easy_init();
        long status = 0;
        curl_easy_setopt(easy, CURLOPT_URL, url);
        curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(easy, CURLOPT_TIMEOUT, 5L);
        curl_easy_setopt(easy, CURLOPT_OPENSOCKETFUNCTION, open_socket);
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, drop);
        CURLcode code = curl_easy_perform(easy);
        curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
        printf("held up to %d, socket %d: %d %s, status %ld\n", held, last_socket, (int)code, curl_easy_strerror(code), status);
        curl_easy_cleanup(easy);
    }
    return 0;
}
