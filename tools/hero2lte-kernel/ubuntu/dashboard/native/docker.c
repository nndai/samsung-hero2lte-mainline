/* Socket-activated, fixed query only. Never consumes client input. */
#include <curl/curl.h>
#include <json-c/json.h>
#include <poll.h>
#include <sys/socket.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
static char data[1024*1024];
static size_t used;
static size_t receive(char *buf,size_t size,size_t n,void *arg){
    size_t len=size*n;
    if(len>=sizeof data-used)return 0;
    memcpy(data+used,buf,len);used+=len;return len;
}
static const char *field(json_object *o,const char *key){
    const char *p=json_object_get_string(json_object_object_get(o,key));return p?p:"";
}
static void reply(int fd){
    CURL *c=curl_easy_init();if(!c)return;
    used=0;
    curl_easy_setopt(c,CURLOPT_UNIX_SOCKET_PATH,"/run/docker.sock");
    curl_easy_setopt(c,CURLOPT_URL,"http://localhost/containers/json?all=1");
    curl_easy_setopt(c,CURLOPT_PROXY,"");
    curl_easy_setopt(c,CURLOPT_TIMEOUT_MS,650L);
    curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,receive);
    curl_easy_setopt(c,CURLOPT_FAILONERROR,1L);
    CURLcode rc=curl_easy_perform(c);curl_easy_cleanup(c);
    if(rc!=CURLE_OK)return;
    data[used]=0;
    json_object *list=json_tokener_parse(data);
    if(json_object_is_type(list,json_type_array)){
        dprintf(fd,"+");
        for(size_t i=0;i<json_object_array_length(list)&&i<128;i++){
            json_object *item=json_object_array_get_idx(list,i);
            json_object *names=json_object_object_get(item,"Names");
            if(!json_object_is_type(names,json_type_array))continue;
            const char *name=json_object_get_string(json_object_array_get_idx(names,0));
            if(name)dprintf(fd,"%s%.100s\t%.180s\t%.100s",i?"\n":"",name+(*name=='/'),field(item,"Image"),field(item,"Status"));
        }
    }
    json_object_put(list);
}
int main(void){
    signal(SIGPIPE,SIG_IGN);
    struct pollfd sock={3,POLLIN,0};
    while(poll(&sock,1,14000)>0){
        int fd=accept4(3,NULL,NULL,SOCK_CLOEXEC|SOCK_NONBLOCK);
        if(fd<0)break;
        reply(fd);close(fd);
    }
    return 0;
}
