// SPDX-License-Identifier: GPL-2.0-only
// USB dashboard only. Policy is applied once before wpa_supplicant starts.
// No signal sampling or roam loop on the host.
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <openssl/evp.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CONFIG "/etc/ss7e/wifi.conf"
#define BACKUP CONFIG ".dashboard-rollback"
#define PARAM "/sys/module/brcmfmac/parameters/hero_roam_mode"
#define WPA "timeout 5 /usr/sbin/wpa_cli -s /run/ss7e-wifi-client -i wlp1s0 "
#define RESTART "timeout 15 systemctl restart ss7e-wifi.service"
#define MAX_REPLY 32000
#define MAX_BSS 48

typedef struct json_object J;
static const char *const modes[] = {"auto", "prefer5", "prefer24", "lock"};

static int mode_number(const char *name)
{
    for (size_t i = 0; i < sizeof(modes) / sizeof(*modes); ++i)
        if (!strcmp(modes[i], name)) return (int)i;
    return -1;
}

static int saved_mode(void)
{
    FILE *f = fopen(CONFIG, "re");
    if (!f) return -1;
    char line[256], name[32];
    int mode = 0;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, " id_str=\"ss7e-%31[a-z0-9]", name) == 1) {
            mode = mode_number(name);
            break;
        }
    }
    fclose(f);
    return mode;
}

static int apply_mode(void)
{
    // A reset during a pending change must not strand a headless server.
    if (access(BACKUP, F_OK) == 0 && access("/run/ss7e-wifi-client/pending", F_OK) &&
        rename(BACKUP, CONFIG)) return 1;
    int mode = saved_mode();
    if (mode < 0) return 1;
    int fd = open(PARAM, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT && mode == 0 ? 0 : 1;
    char value = '0' + mode;
    int rc = write(fd, &value, 1) == 1 ? 0 : 1;
    close(fd);
    return rc;
}

static void put(J *obj, const char *key, const char *value)
{
    json_object_object_add(obj, key, json_object_new_string(value));
}

static const char *get(J *obj, const char *key)
{
    if (!json_object_is_type(obj, json_type_object)) return "";
    J *field = json_object_object_get(obj, key);
    if (!json_object_is_type(field, json_type_string)) return "";
    const char *s = json_object_get_string(field);
    return strlen(s) == (size_t)json_object_get_string_len(field) ? s : "";
}

static J *reply(const char *phase, const char *message)
{
    J *obj = json_object_new_object();
    put(obj, "phase", phase);
    if (message) put(obj, "message", message);
    return obj;
}

static void hex(char *out, const unsigned char *data, size_t len)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < len; ++i) {
        *out++ = digits[data[i] >> 4];
        *out++ = digits[data[i] & 15];
    }
    *out = 0;
}

// Decode the escaped octets from wpa_supplicant, including binary SSIDs.
static int ssid_bytes(const char *s, unsigned char raw[33])
{
    int n = 0;
    while (*s) {
        if (n == 32) return 0;
        unsigned char c = *s++;
        if (c == '\\') {
            c = *s++;
            if (!c) return 0;
            if (c == 'x' && isxdigit((unsigned char)s[0]) && isxdigit((unsigned char)s[1])) {
                char pair[] = {s[0], s[1], 0};
                c = strtoul(pair, NULL, 16);
                s += 2;
            } else if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            else if (c != '"' && c != '\\') return 0;
        }
        raw[n++] = c;
    }
    raw[n] = 0;
    return n;
}

struct ap {
    char mac[18], label[132], flags[160];
    const char *security;
    unsigned char ssid[33];
    int bytes, freq, dbm;
};

static int by_signal(const void *a, const void *b)
{
    return ((const struct ap *)b)->dbm - ((const struct ap *)a)->dbm;
}

static J *scan(void)
{
    char line[768] = "";
    FILE *f = popen(WPA "scan", "re");
    if (!f) return reply("error", "Cannot start scan.");
    bool ok = fgets(line, sizeof(line), f) && (!strcmp(line, "OK\n") || !strcmp(line, "FAIL-BUSY\n"));
    if (pclose(f) || !ok) return reply("error", "Wi-Fi scan unavailable.");
    sleep(4);
    f = popen(WPA "scan_results", "re");
    if (!f) return reply("error", "Cannot read scan results.");
    struct ap list[256];
    size_t count = 0;
    while (fgets(line, sizeof(line), f)) {
        if (count == 256) continue;
        struct ap *ap = &list[count];
        if (sscanf(line, "%17[0-9a-fA-F:]\t%d\t%d\t%159[^\t]\t%131[^\n]",
                   ap->mac, &ap->freq, &ap->dbm, ap->flags, ap->label) != 5 ||
            strlen(ap->mac) != 17) continue;
        // sscanf whitespace would otherwise discard leading SSID spaces.
        char *label = strrchr(line, '\t');
        if (!label) continue;
        ++label;
        label[strcspn(label, "\r\n")] = 0;
        ap->bytes = ssid_bytes(label, ap->ssid);
        if (!ap->bytes || strlen(label) >= sizeof(ap->label)) continue;
        strcpy(ap->label, label);
        ap->security = !strcmp(ap->flags, "[ESS]") ? "open" :
                       strstr(ap->flags, "WPA2-PSK") ? "wpa2" : "unsupported";
        ++count;
    }
    if (pclose(f)) return reply("error", "Cannot read scan results.");
    qsort(list, count, sizeof(*list), by_signal);
    J *out = reply("scanned", NULL), *nets = json_object_new_array();
    json_object_object_add(out, "networks", nets);
    for (size_t i = 0; i < count && i < MAX_BSS; ++i) {
        struct ap *ap = &list[i];
        J *net = json_object_new_object();
        char id[65];
        hex(id, ap->ssid, ap->bytes);
        put(net, "id", id);
        put(net, "name", ap->label);
        put(net, "bssid", ap->mac);
        put(net, "security", ap->security);
        put(net, "flags", ap->flags);
        int ch = ap->freq == 2484 ? 14 : (ap->freq - (ap->freq < 5000 ? 2407 : 5000)) / 5;
        json_object_object_add(net, "frequency", json_object_new_int(ap->freq));
        json_object_object_add(net, "signal", json_object_new_int(ap->dbm));
        json_object_object_add(net, "channel", json_object_new_int(ch));
        json_object_array_add(nets, net);
        if (strlen(json_object_to_json_string_ext(out, JSON_C_TO_STRING_PLAIN)) >= MAX_REPLY - 512) {
            json_object_array_del_idx(nets, i, 1);
            break;
        }
    }
    return out;
}

static bool stage(J *net, const char *pass, int mode)
{
    const char *id = get(net, "id");
    unsigned char raw[33], key[32];
    int n = ssid_bytes(get(net, "name"), raw);
    char psk[65] = "", country[3] = "", line[256];
    if (!n) return false;
    if (!strcmp(get(net, "security"), "wpa2")) {
        if (strlen(pass) < 8 || strlen(pass) > 63) return false;
        for (const char *p = pass; *p; ++p)
            if (*p < 32 || *p > 126) return false;
        if (!PKCS5_PBKDF2_HMAC_SHA1(pass, strlen(pass), raw, n, 4096, sizeof(key), key))
            return false;
        hex(psk, key, sizeof(key));
        OPENSSL_cleanse(key, sizeof(key));
    } else if (*pass || strcmp(get(net, "security"), "open")) return false;
    FILE *old = fopen(CONFIG, "re");
    if (!old) return false;
    while (fgets(line, sizeof(line), old))
        if (sscanf(line, "country=%2[A-Z]", country) == 1) break;
    fclose(old);
    char path[] = "/etc/ss7e/.wifi-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(path); return false; }
    fprintf(f, "ctrl_interface=/run/wpa_supplicant\n");
    if (strlen(country) == 2) fprintf(f, "country=%s\n", country);
    fprintf(f, "network={\n    ssid=%s\n    id_str=\"ss7e-%s\"\n", id, modes[mode]);
    if (mode == 3) fprintf(f, "    bssid=%s\n", get(net, "bssid"));
    if (*psk) fprintf(f, "    psk=%s\n", psk);
    fprintf(f, "    key_mgmt=%s\n}\n", *psk ? "WPA-PSK" : "NONE");
    bool ok = !fflush(f) && !ferror(f) && !fsync(fd);
    if (fclose(f)) ok = false;
    if (ok && !link(CONFIG, BACKUP)) {
        if (!rename(path, CONFIG)) return true;
        unlink(BACKUP);
    }
    unlink(path);
    return false;
}

static bool connected(J *out, J *net, int mode)
{
    char line[384];
    FILE *f = popen(WPA "status", "re");
    if (!f) return false;
    bool up = false, match = false;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "wpa_state=COMPLETED")) up = true;
        if (!strncmp(line, "bssid=", 6)) put(out, "activeBssid", line + 6);
        if (!strncmp(line, "freq=", 5)) put(out, "activeFrequency", line + 5);
        if (!strncmp(line, "ip_address=", 11)) put(out, "ip", line + 11);
        if (!strncmp(line, "ssid=", 5)) {
            unsigned char raw[33];
            char id[65];
            hex(id, raw, ssid_bytes(line + 5, raw));
            match = !net || !strcmp(id, get(net, "id"));
        }
    }
    if (pclose(f) || !up || !match) return false;
    return !net || mode != 3 || !strcmp(get(out, "activeBssid"), get(net, "bssid"));
}

static J *associate(J *net, const char *pass, int mode)
{
    if (mode < 0 || (mode && access(PARAM, F_OK)))
        return reply("error", "This mode requires a roaming-capable kernel.");
    const char *pending = "/run/ss7e-wifi-client/pending";
    int fd = open(pending, O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
    if (fd < 0) return reply("error", "Cannot start Wi-Fi change.");
    close(fd);
    if (!stage(net, pass, mode)) {
        unlink(pending);
        return reply("error", "Check the network and password. No change made.");
    }
    if (!system("timeout 15 systemctl stop ss7e-wifi.service") &&
        !system("timeout 5 networkctl reconfigure wlp1s0") &&
        !system("timeout 5 ip -4 addr flush dev wlp1s0 scope global") && !system(RESTART)) {
        int without_ip = 0;
        for (int i = 0; i < 40; ++i) {
            sleep(1);
            J *result = reply("connected", NULL);
            if (connected(result, net, mode)) {
                struct in_addr addr;
                if (inet_pton(AF_INET, get(result, "ip"), &addr) == 1 && !unlink(BACKUP)) {
                    unlink(pending);
                    return result;
                }
                // A brief carrier flap during a roam retains the lease.
                // Only retry DHCP here, during a user-initiated change.
                if (++without_ip == 8)
                    (void)!system("timeout 5 networkctl renew wlp1s0");
                if (without_ip == 18)
                    (void)!system("timeout 5 networkctl reconfigure wlp1s0");
            }
            json_object_put(result);
        }
    }
    unlink(pending);
    if (rename(BACKUP, CONFIG) || system(RESTART))
        return reply("error", "Connection and rollback failed. Check the USB console.");
    return reply("error", "Connection failed. Previous Wi-Fi settings restored.");
}

static int launch(int client, J *state, J *req)
{
    bool scanning = !strcmp(get(req, "action"), "scan");
    J *net = NULL, *nets = json_object_object_get(state, "networks");
    if (!scanning) {
        if (!json_object_is_type(nets, json_type_array)) return -1;
        for (size_t i = 0; i < json_object_array_length(nets); ++i) {
            J *candidate = json_object_array_get_idx(nets, i);
            if (!strcmp(get(req, "bssid"), get(candidate, "bssid"))) net = candidate;
        }
        if (!net || !strcmp(get(net, "security"), "unsupported")) return -1;
    }
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        close(client);
        close(3);
        close(pair[0]);
        alarm(110);
        int mode = json_object_object_get(req, "mode") ? mode_number(get(req, "mode")) : 0;
        J *result = scanning ? scan() : associate(net, get(req, "password"), mode);
        const char *text = json_object_to_json_string_ext(result, JSON_C_TO_STRING_PLAIN);
        _exit(send(pair[1], text, strlen(text), MSG_NOSIGNAL) < 0);
    }
    close(pair[1]);
    if (pid < 0) { close(pair[0]); return -1; }
    return pair[0];
}

static J *request(int client, J *state, int *worker)
{
    char line[1025];
    size_t n = 0;
    struct timeval tv = {.tv_sec = 1};
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    while (n < sizeof(line) - 1) {
        ssize_t len = read(client, line + n, sizeof(line) - 1 - n);
        if (len <= 0) break;
        n += len;
        if (memchr(line, '\n', n)) break;
    }
    line[n] = 0;
    J *req = n && line[n-1] == '\n' ? json_tokener_parse(line) : NULL;
    const char *action = get(req, "action");
    if (!strcmp(action, "scan") || !strcmp(action, "connect")) {
        if (*worker < 0) {
            *worker = launch(client, state, req);
            bool scan = !strcmp(action, "scan");
            json_object_put(state);
            state = *worker < 0 ? reply("error", "Scan and select a valid network first.")
                                : reply(scan ? "scanning" : "connecting", NULL);
        }
    } else if (strcmp(action, "status")) {
        json_object_put(req);
        return state;
    }
    json_object_put(req);
    return state;
}

int main(int argc, char **argv)
{
    umask(0077);
    if (argc == 2 && !strcmp(argv[1], "--apply")) return apply_mode();
    if (argc != 1 || fcntl(3, F_SETFD, FD_CLOEXEC) < 0) return 1;
    if (access(BACKUP, F_OK) == 0 && (rename(BACKUP, CONFIG) || system(RESTART))) return 1;
    J *state = reply("idle", NULL);
    struct pollfd fds[] = {{.fd = 3, .events = POLLIN}, {.fd = -1, .events = POLLIN}};
    for (;;) {
        int count = poll(fds, 2, fds[1].fd < 0 ? 300000 : -1);
        if (!count) return 0;
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) return 1;
        if (fds[1].revents) {
            char buf[MAX_REPLY + 1];
            ssize_t len = recv(fds[1].fd, buf, MAX_REPLY, 0);
            close(fds[1].fd);
            fds[1].fd = -1;
            wait(NULL);
            if (len <= 0) return 1;
            buf[len] = 0;
            json_object_put(state);
            state = json_tokener_parse(buf);
            if (!state) return 1;
        }
        if (!(fds[0].revents & POLLIN)) continue;
        int fd = accept4(3, NULL, NULL, SOCK_CLOEXEC);
        if (fd < 0) continue;
        state = request(fd, state, &fds[1].fd);
        int mode = saved_mode();
        if (mode >= 0) put(state, "mode", modes[mode]);
        if (fds[1].fd < 0) {
            json_object_object_del(state, "activeBssid");
            json_object_object_del(state, "activeFrequency");
            json_object_object_del(state, "ip");
            if (!connected(state, NULL, mode) || !*get(state, "ip")) {
                if (!strcmp(get(state, "phase"), "connected"))
                    put(state, "phase", "idle");
            }
        }
        const char *text = json_object_to_json_string_ext(state, JSON_C_TO_STRING_PLAIN);
        (void)send(fd, text, strlen(text), MSG_NOSIGNAL);
        close(fd);
    }
}
