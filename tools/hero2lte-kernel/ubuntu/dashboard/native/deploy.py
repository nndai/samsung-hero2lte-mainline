"""Windows deployment via the existing trusted serial console. No TCP setup service."""
from pathlib import Path
import sys, tarfile, io, hashlib, base64, os, re, time
here=Path(__file__).resolve().parent
sys.path.insert(0,str(here.parent/'monitor'))
from device import Session,invoke
settings=Path.home()/'.ss7e'
def upload(s):
    buf=io.BytesIO()
    with tarfile.open(fileobj=buf,mode='w:gz',compresslevel=6) as tar:
        for name in ('monitor','docker-list','install.sh','../dist-native','ss7e-monitor.socket','ss7e-monitor.service','ss7e-docker.socket','ss7e-docker.service','wifi-control','roaming.conf','75-roaming.conf','ss7e-wifi-control.socket','ss7e-wifi-control.service'):
            tar.add(here/name,arcname=Path(name).name)
    data=buf.getvalue()
    print('Sending',len(data),'bytes',flush=True)
    path=s.folder
    enc=base64.b64encode(data)
    s.call('stty -echo')
    try:
        for i in range(0,len(enc),2200):
            s.call('printf %s '+enc[i:i+2200].decode()+' >> '+path+'/package64')
            if i%44000==0: print(i,'/',len(enc),flush=True)
        s.call('base64 -d '+path+'/package64 > '+path+'/bundle.tgz')
        reply=invoke(s,'sha256sum '+path+'/bundle.tgz',50)
        if hashlib.sha256(data).hexdigest() not in reply: raise RuntimeError('Transfer verification failed')
    finally:
        s.call('stty echo')
    result=invoke(s,f'tar -C {path} -mxzf {path}/bundle.tgz && bash {path}/install.sh 2>&1; echo RESULT=$?',70)
    print(result[-1200:])
    if 'RESULT=0' not in result:raise RuntimeError('Install failed')
    save(s)
def save(s):
    settings.mkdir(exist_ok=True)
    output=invoke(s,"cat /etc/ss7e-monitor/auth; openssl x509 -in /etc/ss7e-monitor/cert.pem -noout -fingerprint -sha256; ip -br -4 addr show wlp1s0")
    login=base64.b64decode(re.search(r'Basic ([a-zA-Z0-9+/=]+)',output)[1]).decode()
    host=re.search(r'(\d+\.\d+\.\d+\.\d+)/',output)[1]
    fingerprint=re.search(r'Fingerprint=([\dA-F:]+)',output,re.I)[1]
    user,secret=login.split(':',1)
    (settings/'monitor.txt').write_text(f'https://{host}:8443/\n{user}\n{secret}\nSHA256 {fingerprint}\n')
    print(host,fingerprint,settings/'monitor.txt')
def status(s):
    print(invoke(s,"systemctl show sys-subsystem-net-devices-wlp1s0.device -p ActiveState -p Wants; systemctl is-enabled ss7e-monitor.socket ss7e-docker.socket; ps -C monitor,docker-list -o comm,ni,rss,psr,etime; true"))
    print(invoke(s,"systemctl show ss7e-monitor.service ss7e-docker.service -p Id -p ActiveState -p MainPID -p CPUUsageNSec -p MemoryCurrent; systemctl is-active ss7e-monitor.socket ss7e-docker.socket; journalctl -b -u ss7e-monitor.service -u ss7e-docker.service -n 12 --no-pager; cat /sys/class/power_supply/battery/capacity"))
if __name__=='__main__':
    s=Session()
    try:
        if '--recover' in sys.argv:
            s.port.write(b'\x03\n')
            time.sleep(.7)
            s.call('stty echo')
        s.connect(agent=False)
        {'install':upload,'login':save,'status':status}[sys.argv[1]](s)
    finally:
        if hasattr(s,'folder') and re.fullmatch('/run/ss7e-monitor\\.[A-Za-z0-9]{8}',s.folder):
            s.call('rm -rf -- '+s.folder)
            del s.folder
        s.close()
