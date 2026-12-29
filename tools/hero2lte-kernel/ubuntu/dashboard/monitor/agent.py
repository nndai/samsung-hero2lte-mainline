"""Read-only SS7E telemetry. Runs from RAM on the phone."""
import base64, glob, gzip, json, os, platform, pwd, re, shutil, subprocess, time
from pathlib import Path

def read(path):
    try:
        return Path(path).read_text(errors='replace').strip()
    except OSError:
        return ''

def run(*cmd):
    try:
        return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                              timeout=2, text=True, errors='replace').stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        return ''

def value(path, scale=1):
    try:
        return round(int(read(path)) / scale, 3)
    except ValueError:
        return None

def snapshot():
    residency=[]
    for cluster in (0,4):
        path=f'/sys/devices/system/cpu/cpufreq/policy{cluster}/stats/time_in_state'
        residency.append({freq:int(ticks) for freq,ticks in re.findall(r'(?m)^(\d+)\s+(\d+)$',read(path))})
    cpu = {}
    for line in read('/proc/stat').splitlines():
        if line.startswith('cpu'):
            name,*ticks = line.split()
            ticks = list(map(int,ticks[:8]))
            cpu[name]=[sum(ticks), ticks[3]+ticks[4]]
    temp = {read(z+'/type'):value(z+'/temp',1000) for z in glob.glob('/sys/class/thermal/thermal_zone*')}
    clock = '/sys/devices/system/cpu/cpu%d/cpufreq/'
    cores = [[value(clock%i+p,1000) for p in ('scaling_cur_freq','scaling_min_freq','scaling_max_freq')] for i in range(8)]
    mem={l.split(':')[0]:int(l.split()[1]) for l in read('/proc/meminfo').splitlines()}
    ps=[]
    for p in Path('/proc').glob('[0-9]*'):
        try:
            stat=read(p/'stat')
            a=stat[stat.rindex(')')+2:].split()
            if a[1]=='2' or p.name==str(os.getpid()): continue
            uid=p.stat().st_uid
            try: user=pwd.getpwuid(uid).pw_name
            except KeyError: user=str(uid)
            ps.append([int(p.name),read(p/'comm'),user,a[0],round(int(a[21])*os.sysconf('SC_PAGE_SIZE')/1048576,1),
                       int(a[11])+int(a[12]),a[19]])
        except (IndexError,ValueError,OSError):
            continue
    root=shutil.disk_usage('/')
    net={Path(n).name:[value(n+'/statistics/'+k+'_bytes') for k in ('rx','tx')] for n in glob.glob('/sys/class/net/*')}
    dev=next((n for n in net if n.startswith('wl')),None)
    link=run('iw','dev',dev,'link') if dev else ''
    power='/sys/class/power_supply/'
    battery={k:read(power+'battery/'+k) for k in ('status','capacity','voltage_now','current_now','current_avg','temp','chg_temp','batt_slate_mode','charge_limit','batt_current_ua_now','hv_charger_status','batt_charging_source')}
    battery.update({k:read(power+k+'/online') for k in ('usb','ac')})
    disks={Path(d).name:[value(d+'/size'),read(d+'/stat').split()] for d in glob.glob('/sys/block/*') if re.fullmatch(r'sda|mmcblk\d+|zram0',Path(d).name)}
    units=['docker','containerd','ss7e-wifi','ss7e-mif-dvfs','ss7e-led-systemd-events','systemd-networkd','ssh']
    services=dict(zip(units,run('systemctl','is-active',*units).splitlines()))
    logs=run('journalctl','-b','--no-pager','-n','90','-o','json','--output-fields=MESSAGE,PRIORITY,_SYSTEMD_UNIT,SYSLOG_IDENTIFIER')
    events=[]
    for line in logs.splitlines():
        try:
            e=json.loads(line)
            msg=str(e.get('MESSAGE',''))[:460]
            if re.search(r'password|token|authorization|psk|secret|base64|private.key',msg,re.I): continue
            events.append([int(e['__REALTIME_TIMESTAMP'])//1000,e.get('SYSLOG_IDENTIFIER') or e.get('_SYSTEMD_UNIT','system'),int(e.get('PRIORITY',6)),msg])
        except (KeyError,TypeError,ValueError):
            continue
    return dict(boot=read('/proc/sys/kernel/random/boot_id'),uptime=float(read('/proc/uptime').split()[0]),
        hostname=platform.node(),kernel=platform.release(),os=platform.freedesktop_os_release()['PRETTY_NAME'],
        cpu=cpu,temp=temp,cores=cores,residency=residency,load=read('/proc/loadavg'),mem=mem,ps=ps,hz=os.sysconf('SC_CLK_TCK'),
        root=root,source=run('findmnt','-no','SOURCE,FSTYPE,OPTIONS','/'),disks=disks,zram=read('/sys/block/zram0/mm_stat'),
        swap=read('/proc/swaps'),net=net,dev=dev,link=link,ip=run('ip','-br','-4','addr'),route=run('ip','route','show','default'),
        battery=battery,services=services,containers=run('docker','ps','-a','--format','{{.Names}}\t{{.Image}}\t{{.Status}}') if services.get('docker')=='active' else None,
        events=events[::-1],oled=read('/sys/class/graphics/fb0/blank'),powerlog=run('dmesg','--color=never').splitlines()[-650:])

if __name__=='__main__':
    s=snapshot()
    s['powerlog']=[l for l in s['powerlog'] if re.search('Vnow\\(|AFC charger|slate mode on|reduce_input_current|current is reduced|set_input_current\\]',l)][-24:][::-1]
    print('SS7EDATA:'+base64.b64encode(gzip.compress(json.dumps(s).encode(),1)).decode())
