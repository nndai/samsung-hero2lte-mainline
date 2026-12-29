#include "metrics.h"
#include <event2/event.h>
#include <event2/http.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <openssl/ssl.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/un.h>
#include <net/if.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <time.h>

#define LIMIT 24
#define IDLE_SECONDS 5
static const char *paths[NPAGES]={"/events/overview","/events/cpu","/events/power","/events/storage",
                                 "/events/network","/events/services","/events/logs","/events/processes",
                                 "/events/ram","/events/trend"};
static const int period[NPAGES]={2,1,2,2,1,15,15,3,3,2};
static struct evhttp_request *clients[LIMIT];
static int pages[LIMIT], intervals[LIMIT];
static int cadence(int page){
    int seconds = 15;
    for(int i=0;i<LIMIT;i++)
        if(clients[i] && pages[i]==page && intervals[i]<seconds)
            seconds=intervals[i];
    return seconds;
}
static struct event_base *base;
static struct event *timer,*idle,*journal_event;
static sd_journal *journal;
static char auth[160];
static double next[NPAGES];
static char *previous_logs;
static bool dirty;
static double clock_now(void){
    struct timespec t;clock_gettime(CLOCK_BOOTTIME,&t);return t.tv_sec+t.tv_nsec/1e9;
}
static int subscribed(int page){
    for(int i=0;i<LIMIT;i++)if(clients[i]&&(page<0||pages[i]==page))return 1;
    return 0;
}
static void retire(evutil_socket_t fd,short what,void *arg){
    if(!subscribed(-1))event_base_loopbreak(base);
}
static void postpone(void){
    if(!subscribed(-1))evtimer_add(idle,&(struct timeval){.tv_sec=IDLE_SECONDS});
}
static void disconnected(struct evhttp_connection *conn,void *arg){
    int i=(int)(intptr_t)arg;
    clients[i]=NULL;
    if(!subscribed(pages[i]))next[pages[i]]=0;
    if(journal&&!subscribed(LOGS)){
        if(journal_event)event_free(journal_event);
        journal_event=NULL;
        sd_journal_close(journal);journal=NULL;
        free(previous_logs);previous_logs=NULL;
    }
    if(!subscribed(-1)){
        evtimer_del(timer);postpone();
    }
}
static void send_page(int page,const char *json){
    struct evbuffer *buf=evbuffer_new();
    for(int i=0;i<LIMIT;i++){
        struct evhttp_request *req=clients[i];
        if(!req||pages[i]!=page)continue;
        struct evhttp_connection *conn=evhttp_request_get_connection(req);
        struct bufferevent *bev=evhttp_connection_get_bufferevent(conn);
        if(evbuffer_get_length(bufferevent_get_output(bev))>262144){
            evhttp_connection_free(conn);continue;
        }
        if(json)evbuffer_add_printf(buf,"data: %s\n\n",json);
        else evbuffer_add_printf(buf,": alive\n\n");
        evhttp_send_reply_chunk(req,buf);
    }
    evbuffer_free(buf);
}
static void logs_changed(evutil_socket_t fd,short what,void *arg){
    if(!journal||sd_journal_process(journal)<=0)return;
    /* Coalesce bursts and avoid rescanning journal entries per viewer. */
    dirty=true;
    double now=clock_now();
    if(next[LOGS]>now+0.4){
        next[LOGS]=now+0.4;
        event_active(timer,EV_TIMEOUT,0);
    }
}
static void tick(evutil_socket_t fd,short what,void *arg){
    double now=clock_now(),due=now+16;
    for(int p=0;p<NPAGES;p++){
        if(!subscribed(p))continue;
        if(next[p]<=now+.015){
            bool initial=next[p]==0;
            if (p == LOGS) {
                if (!initial && !dirty && journal_event) {
                    send_page(p, NULL);
                } else {
                    dirty = false;
                    J *entries = journal_entries(journal, false);
                    const char *value = encode(entries);
                    if (!initial && previous_logs && !strcmp(previous_logs, value)) {
                        send_page(p, NULL);
                    } else {
                        free(previous_logs);
                        previous_logs = strdup(value);
                        J *sample = snapshot(p, now);
                        put(sample, "events", json_object_get(entries));
                        send_page(p, encode(sample));
                        drop(sample);
                    }
                    drop(entries);
                }
            } else {
                J *sample = snapshot(p, now);
                send_page(p, encode(sample));
                drop(sample);
            }
            next[p]=now+cadence(p);
        }
        if(next[p]<due)due=next[p];
    }
    if(subscribed(-1)){
        long us=(long)((due-clock_now())*1e6);
        if(us<1000)us=1000;
        struct timeval delay={us/1000000,us%1000000};
        evtimer_add(timer,&delay);
    }
}
static bool usb_dashboard;

static void wifi_request(struct evhttp_request *req, enum evhttp_cmd_type method)
{
    const char *status = "{\"action\":\"status\"}";
    const unsigned char *data = (const unsigned char *)status;
    size_t len = strlen(status);
    if (method == EVHTTP_REQ_POST) {
        struct evkeyvalq *headers = evhttp_request_get_input_headers(req);
        const char *origin = evhttp_find_header(headers, "Origin");
        const char *type = evhttp_find_header(headers, "Content-Type");
        if (!origin || strcmp(origin, "https://192.168.77.2:8443") ||
            !type || strcmp(type, "application/json")) {
            evhttp_send_error(req, 403, "Forbidden");
            return;
        }
        struct evbuffer *input = evhttp_request_get_input_buffer(req);
        len = evbuffer_get_length(input);
        data = len && len <= 768 ? evbuffer_pullup(input, len) : NULL;
        if (!data || memchr(data, '\n', len) || memchr(data, '\r', len)) {
            evhttp_send_error(req, 400, "Invalid request");
            return;
        }
    }

    struct sockaddr_un addr = { .sun_family = AF_UNIX, .sun_path = "/run/ss7e-wifi-control.sock" };
    struct timeval timeout = { .tv_sec = 2 };
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct evbuffer *body = NULL;
    if (fd < 0)
        goto fail;
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        connect(fd, (struct sockaddr *)&addr, sizeof(addr)) ||
        send(fd, data, len, 0) != (ssize_t)len || send(fd, "\n", 1, 0) != 1)
        goto fail;
    body = evbuffer_new();
    if (!body)
        goto fail;
    char bytes[4096];
    ssize_t n;
    while ((n = read(fd, bytes, sizeof(bytes))) > 0)
        if (evbuffer_get_length(body) + (size_t)n > 32768 || evbuffer_add(body, bytes, n))
            goto fail;
    if (n < 0 || !evbuffer_get_length(body))
        goto fail;
    evhttp_add_header(evhttp_request_get_output_headers(req), "Content-Type", "application/json");
    evhttp_send_reply(req, 200, "OK", body);
    evbuffer_free(body);
    close(fd);
    return;

fail:
    if (body)
        evbuffer_free(body);
    if (fd >= 0)
        close(fd);
    evhttp_send_error(req, 503, "Wi-Fi control unavailable");
}

static void page_request(struct evhttp_request *req,void *arg){
    postpone();
    struct evkeyvalq *headers=evhttp_request_get_output_headers(req);
    evhttp_add_header(headers,"Cache-Control","private, no-store");
    evhttp_add_header(headers,"X-Content-Type-Options","nosniff");
    evhttp_add_header(headers,"Content-Security-Policy","default-src 'self'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'; object-src 'none'; base-uri 'none'");
    evhttp_add_header(headers,"Referrer-Policy","no-referrer");
    struct evhttp_connection *conn=evhttp_request_get_connection(req);
    char *peer=NULL;ev_uint16_t port=0;evhttp_connection_get_peer(conn,&peer,&port);
    struct in_addr remote;
    if(!peer||inet_pton(AF_INET,peer,&remote)!=1)goto forbidden;
    uint32_t ip=ntohl(remote.s_addr);
    if(ip>>24!=10 && ip>>16!=0xc0a8 && ip>>20!=0xac1 && ip>>24!=127)goto forbidden;
    const char *url=evhttp_request_get_uri(req);
    if(!url)goto forbidden;
    enum evhttp_cmd_type method = evhttp_request_get_command(req);
    struct evkeyvalq *input_headers = evhttp_request_get_input_headers(req);
    const char *site=evhttp_find_header(input_headers,"Sec-Fetch-Site");
    const char *mode=evhttp_find_header(input_headers,"Sec-Fetch-Mode");
    bool home_navigation = method == EVHTTP_REQ_GET && !strcmp(url, "/") &&
                           mode && !strcmp(mode, "navigate");
    if(site&&strcmp(site,"same-origin")&&strcmp(site,"none")&&!home_navigation)goto forbidden;
    const char *credential=evhttp_find_header(evhttp_request_get_input_headers(req),"Authorization");
    if(!credential||strlen(credential)!=strlen(auth)||CRYPTO_memcmp(credential,auth,strlen(auth))){
        evhttp_add_header(headers,"WWW-Authenticate","Basic realm=\"SS7E Monitor\"");
        evhttp_send_reply(req,401,"Authentication required",NULL);return;
    }
    if (!strcmp(url, "/api/wifi")) {
        if (!usb_dashboard || ip != 0xc0a84d01)
            goto forbidden;
        wifi_request(req, method);
        return;
    }
    if (method != EVHTTP_REQ_GET) {
        evhttp_send_error(req, 405, "Method not allowed");
        return;
    }
    if (!strcmp(url, "/api/containers") || !strcmp(url, "/api/power-events")) {
        struct evbuffer *body = evbuffer_new();
        if (!body) {
            evhttp_send_error(req, 500, NULL);
            return;
        }
        const char *json = encode(details(!strcmp(url, "/api/containers")));
        evbuffer_add(body, json, strlen(json));
        evhttp_add_header(headers, "Content-Type", "application/json");
        evhttp_send_reply(req, 200, "OK", body);
        evbuffer_free(body);
        return;
    }
    size_t length = strcspn(url, "?");
    const char *query = url + length;
    int minimum = 0;
    if (!strcmp(query, "?min=5")) minimum = 5;
    else if (!strcmp(query, "?min=10")) minimum = 10;
    else if (*query) goto forbidden;
    if (length == strlen("/events/hardware") && !strncmp(url, "/events/hardware", length)) {
        url = paths[CPU];
        length = strlen(url);
    }
    for(int p=0;p<NPAGES;p++)if(length==strlen(paths[p]) && !strncmp(url,paths[p],length)){

        /* A vanished Wi-Fi client may never send FIN. Bound unacknowledged writes. */
        int timeout_ms=15000;
        int fd=bufferevent_getfd(evhttp_connection_get_bufferevent(conn));
        setsockopt(fd,IPPROTO_TCP,TCP_USER_TIMEOUT,&timeout_ms,sizeof timeout_ms);
        int i=0;while(i<LIMIT&&clients[i])i++;
        if(i==LIMIT){evhttp_send_reply(req,503,"Busy",NULL);return;}
        intervals[i]=minimum>period[p]?minimum:period[p];
        clients[i]=req;pages[i]=p;evtimer_del(idle);
        evhttp_add_header(headers,"Content-Type","text/event-stream");
        evhttp_connection_set_closecb(conn,disconnected,(void*)(intptr_t)i);
        evhttp_send_reply_start(req,200,"OK");
        if(p==LOGS&&!journal){
            journal=open_journal();
            if(journal){
                int watch=sd_journal_get_fd(journal);
                if(watch>=0){
                    journal_event=event_new(base,watch,EV_READ|EV_PERSIST,logs_changed,NULL);
                    event_add(journal_event,NULL);
                }
            }
        }
        next[p]=0;
        event_active(timer,EV_TIMEOUT,0);
        return;
    }
    const char *file=url+1;
    if(!strcmp(url,"/"))file="index.html";
    else if(strcmp(url,"/icons.svg")&&strcmp(url,"/device.svg")&&strcmp(url,"/index.html")&&
        (strncmp(url,"/assets/",8)||strchr(url+8,'/')||strstr(url,"..")))goto forbidden;
    const char *ext=strrchr(file,'.');
    if(!ext)goto forbidden;
    const char *mime=!strcmp(ext,".js")?"application/javascript":!strcmp(ext,".css")?"text/css":
        !strcmp(ext,".svg")?"image/svg+xml":!strcmp(ext,".html")?"text/html; charset=utf-8":NULL;
    if(!mime)goto forbidden;
    int f=open(file,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    struct stat st;
    if(f<0||fstat(f,&st)||!S_ISREG(st.st_mode)){
        if(f>=0)close(f);
        evhttp_send_reply(req,404,"Not found",NULL);return;
    }
    struct evbuffer *body=evbuffer_new();
    if(!strncmp(url,"/assets/",8)){
        evhttp_remove_header(headers,"Cache-Control");
        evhttp_add_header(headers,"Cache-Control","private, max-age=31536000, immutable");
    }
    evhttp_add_header(headers,"Content-Type",mime);
    if(evbuffer_add_file(body,f,0,st.st_size)<0){
        close(f);evhttp_send_reply(req,500,"Read failed",NULL);
    }else evhttp_send_reply(req,200,"OK",body);
    evbuffer_free(body);return;
forbidden:
    evhttp_send_reply(req,403,"Forbidden",NULL);
}
static struct bufferevent *tls(struct event_base *b,void *ctx){
    return bufferevent_openssl_socket_new(b,-1,SSL_new(ctx),BUFFEREVENT_SSL_ACCEPTING,
                                        BEV_OPT_CLOSE_ON_FREE|BEV_OPT_DEFER_CALLBACKS);
}
int main(void){
    signal(SIGPIPE,SIG_IGN);
    FILE *f=fopen("/etc/ss7e-monitor/auth","re");
    if(!f||!fgets(auth,sizeof auth,f)||strlen(auth)<32)return 1;
    fclose(f);auth[strcspn(auth,"\r\n")]=0;
    SSL_CTX *ctx=SSL_CTX_new(TLS_server_method());
    if(!ctx||!SSL_CTX_set_min_proto_version(ctx,TLS1_2_VERSION)||
       SSL_CTX_use_certificate_file(ctx,"/etc/ss7e-monitor/cert.pem",SSL_FILETYPE_PEM)!=1||
       SSL_CTX_use_PrivateKey_file(ctx,"/etc/ss7e-monitor/key.pem",SSL_FILETYPE_PEM)!=1||
       SSL_CTX_check_private_key(ctx)!=1)return 2;
    base=event_base_new();timer=evtimer_new(base,tick,NULL);idle=evtimer_new(base,retire,NULL);
    struct evhttp *http=evhttp_new(base);
    evhttp_set_bevcb(http,tls,ctx);evhttp_set_timeout(http,25);
    char interface[IFNAMSIZ] = {0};
    socklen_t interface_len = sizeof(interface);
    usb_dashboard = !getsockopt(3, SOL_SOCKET, SO_BINDTODEVICE, interface, &interface_len) &&
                    !strcmp(interface, "usb0");
    evhttp_set_max_headers_size(http,8192);
    evhttp_set_max_body_size(http,usb_dashboard ? 768 : 0);
    evhttp_set_allowed_methods(http,usb_dashboard ? EVHTTP_REQ_GET | EVHTTP_REQ_POST : EVHTTP_REQ_GET);
    evhttp_set_gencb(http,page_request,NULL);
    if(evutil_make_socket_nonblocking(3)<0||evhttp_accept_socket(http,3)<0)return 3;
    postpone();event_base_dispatch(base);return 0;
}
