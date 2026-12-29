#include "metrics.h"
#include <ctype.h>
#include <dirent.h>
#include <glob.h>
#include <pwd.h>
#include <math.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/statvfs.h>
#include <sys/stat.h>
#include <time.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-id128.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>

static size_t readfile(const char *path,char *buf,size_t size) {
    FILE *f=fopen(path,"re");
    size_t n=0;
    if(f){ n=fread(buf,1,size-1,f); fclose(f); }
    while(n && isspace((unsigned char)buf[n-1])) --n;
    buf[n]=0; return n;
}
J *text(const char *path){char buf[4096]; readfile(path,buf,sizeof buf);return str(buf);}
static J *number(const char *path,int divisor){
    char buf[64]; if(!readfile(path,buf,sizeof buf))return NULL;
    long long v=atoll(buf); return divisor==1?num(v):real((double)v/divisor);
}
static J *numbers(char *p,int limit) {
    J *a=arr();
    while(limit--){
        char *end; long long v=strtoll(p,&end,10);
        if(p==end)break;
        add(a,num(v)); p=end;
    }
    return a;
}
static J *temperatures(bool cpu_only)
{
    char path[256], key[128];
    J *temps=obj();glob_t zones={0};
    glob("/sys/class/thermal/thermal_zone*",0,NULL,&zones);
    for(size_t i=0;i<zones.gl_pathc;i++){
        snprintf(path,sizeof path,"%s/type",zones.gl_pathv[i]);
        if(!readfile(path,key,sizeof key))continue;
        bool cpu = !strcmp(key,"apollo-cpu") || !strcmp(key,"mngs-cpu");
        if (cpu != cpu_only) continue;
        if (json_object_object_get_ex(temps, key, NULL)) {
            const char *zone = strrchr(zones.gl_pathv[i], '/') + 1;
            size_t len = strlen(key);
            snprintf(key + len, sizeof key - len, " (%s)", zone);
        }
        snprintf(path,sizeof path,"%s/temp",zones.gl_pathv[i]);
        put(temps,key,number(path,1000));
    }
    globfree(&zones);return temps;
}

static J *other_temperatures(void)
{
    J *out = obj();
    put(out, "thermal", temperatures(false));
    return out;
}

static J *cpu_temperatures(void)
{
    J *out = obj();
    put(out, "temp", temperatures(true));
    return out;
}

static J *processor_sample(bool aggregate) {
    char line[512],key[40],path[256];
    J *o=obj(),*cpu=obj(),*freq=arr(),*res=arr();
    FILE *f=fopen("/proc/stat","re");
    while(f && fgets(line,sizeof line,f) && !strncmp(line,"cpu",3)){
        int pos;
        if(sscanf(line,"%39s%n",key,&pos)!=1)break;
        J *a=arr();
        long long sum=0,idle=0;
        char *cursor = line + pos;
        for(int i=0;i<8;i++){
            char *end;
            long long t = strtoll(cursor, &end, 10);
            if (end == cursor) break;
            cursor = end;
            sum+=t;if(i==3||i==4)idle+=t;
        }
        add(a,num(sum));add(a,num(idle));put(cpu,key,a);
        if (aggregate) break;
    }
    if(f)fclose(f);
    put(o,"cpu",cpu);
    if (aggregate) {
        drop(freq);
        drop(res);
        return o;
    }
    for(int c=0;c<=4;c+=4){
        J *cl=arr(),*states=obj();
        const char *fields[]={"scaling_cur_freq","scaling_min_freq","scaling_max_freq"};
        for(int i=0;i<3;i++){
            snprintf(path,sizeof path,"/sys/devices/system/cpu/cpufreq/policy%d/%s",c,fields[i]);
            add(cl,number(path,1000));
        }
        for(int i=0;i<4;i++)add(freq,json_object_get(cl));
        drop(cl);
        snprintf(path,sizeof path,"/sys/devices/system/cpu/cpufreq/policy%d/stats/time_in_state",c);
        f=fopen(path,"re");
        if(f){
            long long ticks;
            while(fscanf(f,"%39s %lld",key,&ticks)==2)put(states,key,num(ticks));
            fclose(f);
        }
        add(res,states);
    }
    put(o,"cores",freq);put(o,"residency",res);put(o,"load",text("/proc/loadavg"));
    return o;
}

static J *processor(void) { return processor_sample(false); }

/* Background chart needs no clock tables, device inventory or per-core data. */
static J *trend(void)
{
    J *o = processor_sample(true), *b = obj(), *mem = obj();
    put(b, "voltage_now", text("/sys/class/power_supply/battery/voltage_now"));
    put(b, "current_now", text("/sys/class/power_supply/battery/current_now"));
    put(o, "battery", b);
    FILE *f = fopen("/proc/meminfo", "re");
    char line[128], key[40];
    long long kb;
    while (f && fgets(line, sizeof line, f)) {
        if (sscanf(line, "%39[^:]: %lld", key, &kb) != 2) continue;
        if (!strcmp(key, "MemTotal") || !strcmp(key, "MemAvailable"))
            put(mem, key, num(kb));
        if (json_object_object_length(mem) == 2) break;
    }
    if (f) fclose(f);
    put(o, "mem", mem);
    return o;
}

static J *memory(void)
{
    char line[256], key[40], unit[8];
    J *o = obj(), *mem = obj();
    FILE *f = fopen("/proc/meminfo", "re");
    while(f && fgets(line,sizeof line,f)){
        long long kb;
        if (sscanf(line, "%39[^:]: %lld %7s", key, &kb, unit) == 3 && !strcmp(unit, "kB"))
            put(mem, key, num(kb));
    }
    if(f)fclose(f);
    put(o,"mem",mem);return o;
}

static J *memory_clock(void)
{
    J *o = obj();
    put(o, "mifMHz", number("/sys/module/hero_bus/parameters/mif_frequency_khz", 1000));
    return o;
}

static J *interconnect(void)
{
    J *o = obj(), *clock = obj();
    const char *base = "/sys/class/devfreq/hero-int";
    char path[128];
    const char *fields[] = {"cur_freq", "min_freq", "max_freq", "governor"};
    for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) {
        snprintf(path, sizeof path, "%s/%s", base, fields[i]);
        put(clock, fields[i], i == 3 ? text(path) : number(path, 1000000));
    }
    put(clock, "bus0", number("/sys/devices/hero-int/bus0_hz", 1000000));
    put(o, "intClock", clock);
    return o;
}

static J *cpu_policy(void)
{
    J *o = obj(), *policies = arr();
    for (int cluster = 0; cluster <= 4; cluster += 4) {
        char path[128];
        J *policy = obj();
        const char *fields[] = {"scaling_governor", "scaling_driver", "affected_cpus",
                                "cpuinfo_min_freq", "cpuinfo_max_freq"};
        for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) {
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/policy%d/%s",
                     cluster, fields[i]);
            put(policy, fields[i], i < 3 ? text(path) : number(path, 1000));
        }
        add(policies, policy);
    }
    put(o, "cpuPolicy", policies);
    put(o, "onlineCPU", text("/sys/devices/system/cpu/online"));
    put(o, "idleDriver", text("/sys/devices/system/cpu/cpuidle/current_driver"));
    put(o, "idleGovernor", text("/sys/devices/system/cpu/cpuidle/current_governor"));
    return o;
}
static J *identity(void){
    J *o=obj();struct utsname u;
    uname(&u);put(o,"hostname",str(u.nodename));put(o,"kernel",str(u.release));
    FILE *f=fopen("/etc/os-release","re");char line[256],name[200]="Linux";
    while(f&&fgets(line,sizeof line,f))if(sscanf(line,"PRETTY_NAME=\"%199[^\"]",name)==1)break;
    if(f)fclose(f);
    put(o,"os",str(name));return o;
}
static J *rootfs(void) {
    J *o=obj(),*a=arr();struct statvfs v;
    if(!statvfs("/",&v)){
        add(a,num(v.f_blocks*v.f_frsize));add(a,num((v.f_blocks-v.f_bfree)*v.f_frsize));
        add(a,num(v.f_bavail*v.f_frsize));
    }
    put(o,"root",a);
    /* ProtectSystem=strict gives the worker its own read-only mount.
     * Report the host view, omitting access flags if PID 1 is hidden. */
    FILE *f = fopen("/proc/1/mountinfo", "re");
    bool host = f != NULL;
    if (!host) f = fopen("/proc/self/mountinfo", "re");
    char line[2048], dev[128], sub[512], type[64], opts[512], source[1250] = "/";
    while (f && fgets(line, sizeof line, f)) {
        char mount[128], *sep = strstr(line, " - ");
        if (sep && sscanf(line, "%*u %*u %*s %511s %127s %511s", sub, mount, opts) == 3 &&
            !strcmp(mount, "/") && sscanf(sep + 3, "%63s %127s", type, dev) == 2) {
            snprintf(source, sizeof source, "%s[%s] %s%s%s", dev, sub, type,
                     host ? " " : "", host ? opts : "");
            break;
        }
    }
    if (f) fclose(f);
    put(o,"source",str(source));return o;
}
static J *battery(void){
    const char *fields[]={"status","capacity","voltage_now","current_now","current_avg","temp","chg_temp",
        "health","technology","batt_slate_mode","charge_limit","hv_charger_status","batt_charging_source",NULL};
    J *o=obj(),*b=obj();char path[256];
    for(int i=0;fields[i];i++){
        snprintf(path,sizeof path,"/sys/class/power_supply/battery/%s",fields[i]);put(b,fields[i],text(path));
    }
    put(b,"usb",text("/sys/class/power_supply/usb/online"));put(b,"ac",text("/sys/class/power_supply/ac/online"));
    put(o,"battery",b);return o;
}
static J *swapinfo(void){
    J *o=obj();put(o,"swap",text("/proc/swaps"));put(o,"zram",text("/sys/block/zram0/mm_stat"));
    put(o, "zramAlgorithm", text("/sys/block/zram0/comp_algorithm"));
    put(o, "zramCapacity", number("/sys/block/zram0/disksize", 1));
    return o;
}

static J *coil_thermistor(void)
{
    J *o = obj();
    put(o, "coilAdc", number("/sys/class/power_supply/battery/coil_temp_adc", 1));
    return o;
}

static J *storage_info(void)
{
    static const struct { const char *key, *path; } files[] = {
        {"ufsModel", "/sys/block/sda/device/model"},
        {"ufsVendor", "/sys/block/sda/device/vendor"},
        {"ufsRevision", "/sys/block/sda/device/rev"},
        {"ufsState", "/sys/block/sda/device/state"},
        {"ufsSectorSize", "/sys/block/sda/queue/logical_block_size"},
        {"ufsDiscardMax", "/sys/block/sda/queue/discard_max_bytes"},
        {"ufsRuntime", "/sys/bus/platform/devices/155a0000.ufs/power/runtime_status"},
        {"ufsLink", "/sys/bus/platform/devices/155a0000.ufs/power_info/link_state"},
        {"ufsGear", "/sys/bus/platform/devices/155a0000.ufs/power_info/gear"},
        {"ufsLanes", "/sys/bus/platform/devices/155a0000.ufs/power_info/lane"},
        {"ufsMode", "/sys/bus/platform/devices/155a0000.ufs/power_info/mode"},
        {"ufsRate", "/sys/bus/platform/devices/155a0000.ufs/power_info/rate"},
        {"ufsDevicePower", "/sys/bus/platform/devices/155a0000.ufs/power_info/dev_pm"},
        {"sdName", "/sys/block/mmcblk0/device/name"},
        {"sdType", "/sys/block/mmcblk0/device/type"},
        {"sdReadOnly", "/sys/block/mmcblk0/ro"},
    };
    J *o = obj(), *info = obj();
    for (size_t i = 0; i < sizeof files / sizeof *files; i++)
        put(info, files[i].key, text(files[i].path));
    put(o, "storageInfo", info);
    return o;
}
static J *disks(void) {
    J *o=obj(),*all=obj();char path[128],line[512];
    const char *names[]={"sda","mmcblk0","mmcblk1","zram0",NULL};
    for(int i=0;names[i];i++){
        snprintf(path,sizeof path,"/sys/block/%s/stat",names[i]);
        if(!readfile(path,line,sizeof line))continue;
        snprintf(path,sizeof path,"/sys/block/%s/size",names[i]);
        J *a=arr();add(a,number(path,1));add(a,numbers(line,20));put(all,names[i],a);
    }
    put(o,"disks",all);return o;
}
static J *processes(void){
    DIR *d=opendir("/proc");struct dirent *e;J *o=obj(),*ps=arr();
    char path[64],line[4096],uid[32];struct stat st;
    while(d && (e=readdir(d)) && json_object_array_length(ps)<1024){
        if(!isdigit(e->d_name[0]))continue;
        int pid=atoi(e->d_name);
        snprintf(path,sizeof path,"/proc/%d/stat",pid);
        if(!readfile(path,line,sizeof line)||stat(path,&st))continue;
        char *name=strchr(line,'('),*end=strrchr(line,')');
        if(!name||!end||end<=name)continue;
        *end=0;
        char state[2];long long ut,sy,start,rss;int parent, threads, nice;
        if(sscanf(end+1," %1s %d %*s %*s %*s %*s %*s %*s %*s %*s %*s %lld %lld %*s %*s %*s %d %d %*s %lld %*s %lld",
            state,&parent,&ut,&sy,&nice,&threads,&start,&rss)!=8 || parent==2 ||pid==2)continue;
        struct passwd *pw=getpwuid(st.st_uid);
        snprintf(uid,sizeof uid,"%u",st.st_uid);
        J *a=arr();add(a,num(pid));add(a,str(name+1));add(a,str(pw?pw->pw_name:uid));add(a,str(state));
        add(a,real(round(rss*sysconf(_SC_PAGESIZE)*10./1048576)/10));add(a,num(ut+sy));
        snprintf(uid,sizeof uid,"%lld",start);add(a,str(uid));
        add(a,num(parent));add(a,num(threads));add(a,num(nice));add(ps,a);
    }
    if(d)closedir(d);
    put(o,"ps",ps);put(o,"hz",num(sysconf(_SC_CLK_TCK)));return o;
}
static J *services(void){
    sd_bus *bus = NULL;
    sd_bus_message *reply = NULL;
    J *out = obj(), *states = obj(), *units = arr();
    if (sd_bus_open_system(&bus) >= 0) {
        sd_bus_set_method_call_timeout(bus, 500000);
        int rc = sd_bus_call_method(bus, "org.freedesktop.systemd1",
            "/org/freedesktop/systemd1", "org.freedesktop.systemd1.Manager",
            "ListUnitsByPatterns", NULL, &reply, "asas", 0, 1, "*.service");
        if (rc >= 0 && sd_bus_message_enter_container(reply, 'a', "(ssssssouso)") > 0) {
            const char *name, *description, *load, *active, *sub, *following, *path, *job, *job_path;
            uint32_t id;
            while (sd_bus_message_read(reply, "(ssssssouso)", &name, &description,
                   &load, &active, &sub, &following, &path, &id, &job, &job_path) > 0) {
                size_t length = strlen(name);
                if (length <= 8 || strcmp(name + length - 8, ".service")) continue;
                char unit[256];
                snprintf(unit, sizeof unit, "%.*s", (int)length - 8, name);
                put(states, unit, str(active));
                J *row = arr();
                add(row, str(unit)); add(row, str(load)); add(row, str(sub));
                add(row, str(description)); add(units, row);
            }
        }
        sd_bus_message_unref(reply);
        sd_bus_flush_close_unref(bus);
    }
    put(out, "services", states);
    put(out, "units", units);
    return out;
}

static J *containers(void) {
    J *o = obj();
    char buf[65536];size_t len=0;
    {
        int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
        struct sockaddr_un addr={.sun_family=AF_UNIX,.sun_path="/run/ss7e-docker.sock"};
        if(fd>=0&&connect(fd,(void*)&addr,sizeof addr)==0){
            struct timeval tv={1,0};setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv);
            ssize_t n;
            while(len<sizeof buf-1 && (n=read(fd,buf+len,sizeof buf-1-len))>0)len+=n;
        }
        if(fd>=0)close(fd);
    }
    buf[len]=0;
    put(o,"containers",len&&buf[0]=='+'?str(buf+1):NULL);
    return o;
}
sd_journal *open_journal(void){
    sd_journal *j=NULL;sd_id128_t id;char match[64];
    if(sd_id128_get_boot(&id)<0||sd_journal_open(&j,SD_JOURNAL_LOCAL_ONLY)<0)return NULL;
    snprintf(match,sizeof match,"_BOOT_ID="SD_ID128_FORMAT_STR,SD_ID128_FORMAT_VAL(id));
    if(sd_journal_add_match(j,match,0)<0){sd_journal_close(j);return NULL;}
    return j;
}
static void field(sd_journal *j,const char *key,char *buf,size_t cap){
    const void *data;size_t len,off=strlen(key)+1;
    buf[0]=0;
    if(sd_journal_get_data(j,key,&data,&len)<0||len<=off)return;
    size_t n=len-off<cap-1?len-off:cap-1;
    memcpy(buf,(const char*)data+off,n);buf[n]=0;
}
static bool routine_charge_log(const char *msg)
{
    return !strncasecmp(msg, "max77", 5) ||
           !strncmp(msg, "sec-battery ", 12) ||
           !strncmp(msg, "sec_bat_", 8) ||
           !strncmp(msg, "[FG] ", 5) ||
           !strncmp(msg, "muic_print_reg_", 15);
}

J *journal_entries(sd_journal *j,bool power){
    J *a=arr();char msg[461],src[100],pri[5];uint64_t us;
    if(!j||sd_journal_seek_tail(j)<0)return a;
    for(int i=0;i<450&&sd_journal_previous(j)>0;i++){
        field(j,"MESSAGE",msg,sizeof msg);field(j,"SYSLOG_IDENTIFIER",src,sizeof src);
        if(!msg[0]||strcasestr(msg,"password")||strcasestr(msg,"token")||strcasestr(msg,"psk")||
           strcasestr(msg,"secret")||strcasestr(msg,"authorization")||strcasestr(msg,"private key")||
           strcasestr(msg,"base64")||strcasestr(msg,"session opened"))continue;
        field(j,"PRIORITY",pri,sizeof pri);
        int priority=pri[0]?atoi(pri):6;
        if(priority>=6&&!strcmp(src,"kernel")&&routine_charge_log(msg))continue;
        if(sd_journal_get_realtime_usec(j,&us)<0)continue;
        if(power){
            if(strcmp(src,"kernel")||!(strstr(msg,"Vnow(")||strstr(msg,"AFC charger")||
              strstr(msg,"slate mode on")||strstr(msg,"reduce_input_current")||strstr(msg,"current is reduced")||strstr(msg,"set_input_current]")))continue;
            char line[512];time_t t=us/1000000;struct tm tm;
            gmtime_r(&t,&tm);snprintf(line,sizeof line,"%02d:%02d:%02d UTC  %s",tm.tm_hour,tm.tm_min,tm.tm_sec,msg);
            add(a,str(line));if(json_object_array_length(a)>=24)break;
        }else{
            J *row=arr();add(row,num(us/1000));add(row,str(src[0]?src:"system"));
            add(row,num(priority));add(row,str(msg));add(a,row);
            if(json_object_array_length(a)>=90)break;
        }
    }
    return a;
}
static J *power_events(void){
    sd_journal *j=open_journal();J *o=obj();
    if(j)sd_journal_add_match(j,"_TRANSPORT=kernel",0);
    put(o,"powerlog",journal_entries(j,true));sd_journal_close(j);return o;
}
J *details(bool docker)
{
    static J *cache[2];
    static time_t sampled[2];
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (!cache[docker] || now.tv_sec - sampled[docker] >= 5) {
        if (cache[docker]) drop(cache[docker]);
        cache[docker] = docker ? containers() : power_events();
        sampled[docker] = now.tv_sec;
    }
    return cache[docker];
}

static J *cpu_idle(void)
{
    struct timespec sampled;
    clock_gettime(CLOCK_MONOTONIC, &sampled);
    J *out = obj(), *cores = arr();
    for (int cpu = 0; cpu < 8; cpu++) {
        J *states = arr();
        for (int state = 0; state < 2; state++) {
            char path[128];
            snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpuidle/state%d/time",
                     cpu, state);
            add(states, number(path, 1));
        }
        add(cores, states);
    }
    put(out, "idle", cores);
    put(out, "idleSampleUs", num(sampled.tv_sec * 1000000LL + sampled.tv_nsec / 1000));
    return out;
}

static J *display(void){
    J *o=obj();put(o,"oled",text("/sys/class/graphics/fb0/blank"));return o;
}

#define P(x) (1u<<(x))
#define SYS (P(OVERVIEW)|P(CPU))
static struct collector {
    unsigned pages;
    int period;
    J *(*read)(void);
    double sampled;
    J *cache;
} jobs[]={
    {SYS,1,processor,0,NULL},{SYS,3600,identity,0,NULL},{SYS|P(TREND),5,cpu_temperatures,0,NULL},
    {P(TREND),2,trend,0,NULL},
    {P(OVERVIEW)|P(POWER),2,battery,0,NULL},
    {P(POWER),5,coil_thermistor,0,NULL},
    {P(OVERVIEW)|P(RAM),3,memory,0,NULL},{P(RAM),3,memory_clock,0,NULL},
    {P(CPU)|P(RAM),3,interconnect,0,NULL},{P(CPU),15,cpu_policy,0,NULL},
    {P(OVERVIEW)|P(STORAGE),30,rootfs,0,NULL},{P(RAM),5,swapinfo,0,NULL},
    {P(STORAGE),5,storage_info,0,NULL},
    {P(OVERVIEW)|P(NETWORK),5,addresses,0,NULL},
    {P(STORAGE),2,disks,0,NULL},{P(NETWORK),1,traffic,0,NULL},{P(NETWORK)|P(OVERVIEW),5,wireless,0,NULL},
    {P(PROCESSES),3,processes,0,NULL},{P(SERVICES),15,services,0,NULL},
    {P(OVERVIEW),5,display,0,NULL},{P(CPU),1,cpu_idle,0,NULL},
    {P(CPU),5,other_temperatures,0,NULL}
};
J *snapshot(enum page id,double now){
    static char boot[64];if(!*boot)readfile("/proc/sys/kernel/random/boot_id",boot,sizeof boot);
    J *o=obj();put(o,"boot",str(boot));put(o,"uptime",real(now));
    for(size_t i=0;i<sizeof jobs/sizeof *jobs;i++){
        struct collector *c=jobs+i;
        if(!(c->pages&P(id)))continue;
        if(!c->cache||now-c->sampled>=c->period-.025){
            if(c->cache)drop(c->cache);
            c->cache=c->read();c->sampled=now;
        }
        if (c->read == disks) put(o,"diskTime",real(c->sampled));
        if (c->read == traffic) put(o,"netTime",real(c->sampled));
        if (c->read == processes) put(o,"psTime",real(c->sampled));
        each(c->cache,k,v){put(o,k,json_object_get(v));}
    }
    return o;
}
