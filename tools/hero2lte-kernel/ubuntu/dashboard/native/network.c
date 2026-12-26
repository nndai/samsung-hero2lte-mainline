#include "metrics.h"
#include <linux/nl80211.h>
#include <netlink/genl/genl.h>
#include <netlink/genl/ctrl.h>
#include <netlink/attr.h>
#include <net/if.h>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <string.h>
#include <stdlib.h>

#define WIFI "wlp1s0"
static struct nlattr *nla_find_nested(struct nlattr *a,int type) {
    return nla_find(nla_data(a),nla_len(a),type);
}
struct radio {char ssid[33];int freq,signal,rx,tx;};
static int rate(struct nlattr *a){
    if(!a)return 0;
    struct nlattr *v=nla_find_nested(a,NL80211_RATE_INFO_BITRATE32);
    if(v)return nla_get_u32(v);
    v=nla_find_nested(a,NL80211_RATE_INFO_BITRATE);
    return v?nla_get_u16(v):0;
}
static int result(struct nl_msg *msg,void *arg){
    struct radio *r=arg;
    struct nlattr *attrs[NL80211_ATTR_MAX+1]={0};
    if(genlmsg_parse(nlmsg_hdr(msg),0,attrs,NL80211_ATTR_MAX,NULL)<0)return NL_SKIP;
    struct nlattr *a=attrs[NL80211_ATTR_SSID],*sta=attrs[NL80211_ATTR_STA_INFO];
    if(a&&nla_len(a)<=32)memcpy(r->ssid,nla_data(a),nla_len(a));
    if(attrs[NL80211_ATTR_WIPHY_FREQ])r->freq=nla_get_u32(attrs[NL80211_ATTR_WIPHY_FREQ]);
    if(sta){
        a=nla_find_nested(sta,NL80211_STA_INFO_SIGNAL);
        if(a)r->signal=(int8_t)nla_get_u8(a);
        r->rx=rate(nla_find_nested(sta,NL80211_STA_INFO_RX_BITRATE));
        r->tx=rate(nla_find_nested(sta,NL80211_STA_INFO_TX_BITRATE));
    }
    return NL_OK;
}
static void query(struct radio *r,int cmd){
    struct nl_sock *sk=nl_socket_alloc();
    if(!sk)return;
    if(genl_connect(sk)<0)goto out;
    struct timeval tv={0,180000};
    setsockopt(nl_socket_get_fd(sk),SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv);
    int id=genl_ctrl_resolve(sk,"nl80211");
    if(id<0)goto out;
    struct nl_msg *msg=nlmsg_alloc();
    if(!msg)goto out;
    nl_socket_modify_cb(sk,NL_CB_VALID,NL_CB_CUSTOM,result,r);
    if(genlmsg_put(msg,NL_AUTO_PORT,NL_AUTO_SEQ,id,0,cmd==NL80211_CMD_GET_STATION?NLM_F_DUMP:0,cmd,0)
       &&!nla_put_u32(msg,NL80211_ATTR_IFINDEX,if_nametoindex(WIFI))&&nl_send_auto(sk,msg)>0)
        nl_recvmsgs_default(sk);
    nlmsg_free(msg);
out:
    nl_socket_free(sk);
}
J *wireless(void){
    J *o=obj();struct radio r={0};char link[350]="";
    unsigned idx=if_nametoindex(WIFI);
    if(idx){
        query(&r,NL80211_CMD_GET_INTERFACE);
        query(&r,NL80211_CMD_GET_STATION);
        J *state=text("/sys/class/net/" WIFI "/operstate");
        if(!strcmp(json_object_get_string(state),"up")){
            char signal[32]="—",rx[32]="—",tx[32]="—";
            if(r.signal)snprintf(signal,sizeof signal,"%d dBm",r.signal);
            if(r.rx)snprintf(rx,sizeof rx,"%.1f MBit/s",r.rx/10.);
            if(r.tx)snprintf(tx,sizeof tx,"%.1f MBit/s",r.tx/10.);
            snprintf(link,sizeof link,"Connected\nSSID: %s\nfreq: %d\nsignal: %s\nrx bitrate: %s\ntx bitrate: %s",
                     *r.ssid?r.ssid:WIFI,r.freq,signal,rx,tx);
        }
        drop(state);
    }
    put(o,"dev",str(idx?WIFI:""));put(o,"link",str(link));return o;
}
J *addresses(void){
    J *o=obj();char ip[2048]="";
    struct ifaddrs *all;
    if(!getifaddrs(&all)){
        for(struct ifaddrs *p=all;p;p=p->ifa_next){
            if(!p->ifa_addr||p->ifa_addr->sa_family!=AF_INET)continue;
            char addr[INET_ADDRSTRLEN];
            inet_ntop(AF_INET,&((struct sockaddr_in*)p->ifa_addr)->sin_addr,addr,sizeof addr);
            snprintf(ip+strlen(ip),sizeof ip-strlen(ip),"%s   %s\n",p->ifa_name,addr);
        }
        freeifaddrs(all);
    }
    put(o,"ip",str(ip));return o;
}
J *traffic(void){
    J *o=obj(),*net=obj();char route[128]="",line[1024],name[64];
    FILE *f=fopen("/proc/net/route","re");unsigned dest,gw;
    while(f&&fgets(line,sizeof line,f)){
        if(sscanf(line,"%63s %x %x",name,&dest,&gw)==3&&!dest){
            struct in_addr in={.s_addr=gw};
            snprintf(route,sizeof route,"default via %s dev %s",inet_ntoa(in),name);break;
        }
    }
    if(f)fclose(f);
    f=fopen("/proc/net/dev","re");
    while(f&&fgets(line,sizeof line,f)){
        unsigned long long rx, tx, packets_in, packets_out, errors_in, errors_out, drops_in, drops_out;
        if (sscanf(line, " %63[^:]: %llu %llu %llu %llu %*s %*s %*s %*s %llu %llu %llu %llu",
                   name, &rx, &packets_in, &errors_in, &drops_in,
                   &tx, &packets_out, &errors_out, &drops_out) != 9) continue;
        J *stats = arr();
        add(stats, num(rx)); add(stats, num(tx));
        add(stats, num(packets_in)); add(stats, num(packets_out));
        add(stats, num(errors_in)); add(stats, num(errors_out));
        add(stats, num(drops_in)); add(stats, num(drops_out));
        put(net, name, stats);
    }
    if(f)fclose(f);
    put(o,"net",net);put(o,"route",str(route));return o;
}
