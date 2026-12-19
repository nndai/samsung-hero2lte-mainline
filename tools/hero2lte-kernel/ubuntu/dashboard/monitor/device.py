"""Deployment helper for the trusted SS7E console, not needed at runtime."""
import sys,base64,re,time,hashlib
from pathlib import Path
from server import Session
commands={
 "probe":"ip -br addr; command -v gcc; command -v openssl; cat /sys/class/power_supply/battery/capacity; ldconfig -p | grep --color=never -E 'lib(json-c|systemd|event|microhttpd|ssl|nl-|crypto|cjson|curl|gnutls)'; df -h /; command -v iw; cat /proc/sys/kernel/random/boot_id; systemctl --version | head -1; ls -ld /opt/ss7e-monitor /etc/ss7e-monitor; date -u; ls /var/lib/apt/lists | head; cat /proc/net/wireless; systemctl is-active ssh",
}
def invoke(s,c,t=25):
    return re.sub(r'\x1b\[[\d;?]*[a-zA-Z]','',s.call(c,t))
if __name__=='__main__':
    s=Session()
    try:
        s.connect()
        print(invoke(s,commands[sys.argv[1]]+'; true',80))
    finally:
        s.close()
