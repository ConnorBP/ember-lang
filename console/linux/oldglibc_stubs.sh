# console/linux/oldglibc_stubs.sh - sourced by test_qemu_oldglibc.sh and tools/arkos/test_export_qemu.sh.
# make_stubs DIR: empty stand-ins for libSDL2's own NEEDED libraries (X11, pulse, alsa, udev ...), so the real SDL2 2.0.9 of the buster sysroot loads under
# qemu-aarch64. Needs the variable SYSROOT (the buster sysroot) and aarch64-linux-gnu-gcc.
make_stubs() {
    local d="$1" L="$SYSROOT/usr/lib/aarch64-linux-gnu/libSDL2-2.0.so.0.9.0"
    [ -f "$L" ] || return 1
    mkdir -p "$d"; : > "$d/empty.c"
    readelf --dyn-syms -W "$L" | awk '$7=="UND" && $8!="" {print $8}' | sed 's/@.*//' | sort -u > "$d/und.txt"
    for lib in libc.so.6 libm.so.6 libdl.so.2 libpthread.so.0 librt.so.1; do
        readelf --dyn-syms -W "$SYSROOT/lib/aarch64-linux-gnu/$lib" | awk '$7!="UND" {print $8}' | sed 's/@.*//'
    done | sort -u > "$d/def.txt"
    comm -23 "$d/und.txt" "$d/def.txt" | grep -vE '^(__gmon_start__|_ITM_.*|__stack_chk_guard|_Jv_.*|__cxa_.*)$' > "$d/need.txt" || true
    grep '^snd_' "$d/need.txt" > "$d/alsa.txt" || true; grep '^pa_' "$d/need.txt" > "$d/pulse.txt" || true
    grep -vE '^(snd_|pa_)' "$d/need.txt" > "$d/rest.txt" || true
    for s in alsa pulse rest; do while read -r f; do echo "void $f(void){}"; done < "$d/$s.txt" > "$d/$s.c"; done
    python3 -I - "$L" "$d" <<'PY'
import subprocess, re, sys, collections
L, d = sys.argv[1], sys.argv[2]
out = subprocess.check_output(['readelf', '--dyn-syms', '-W', L], text=True)
vers = collections.defaultdict(set)
for l in out.splitlines():
    m = re.search(r'UND\s+(\S+?)@(ALSA_\S+|PULSE_0)\s', l)
    if m: vers[m.group(2)].add(m.group(1))
for pref, fn in (('ALSA', 'alsa.map'), ('PULSE', 'pulse.map')):
    with open(d + '/' + fn, 'w') as f:
        for v in sorted(vers):
            if v.startswith(pref): f.write("%s { global: %s; };\n" % (v, "; ".join(sorted(vers[v]))))
PY
    local cc="aarch64-linux-gnu-gcc -shared -nostdlib -nostdinc -fPIC"
    $cc -Wl,-soname,libasound.so.2 -Wl,--version-script="$d/alsa.map" -o "$d/libasound.so.2" "$d/alsa.c"
    $cc -Wl,-soname,libpulse.so.0 -Wl,--version-script="$d/pulse.map" -o "$d/libpulse.so.0" "$d/pulse.c"
    $cc -Wl,-soname,libX11.so.6 -o "$d/libX11.so.6" "$d/rest.c"
    # SDL 2.0.9 dlopens libudev for joystick enumeration and fails SDL_Init without it: an empty udev (no devices, no monitor).
    cat > "$d/udev.c" <<'CEOF'
#define NULL ((void *)0)
static int token;
void *udev_new(void) { return &token; }
void *udev_enumerate_new(void *u) { (void)u; return &token; }
void *udev_unref(void *u) { (void)u; return NULL; }
void *udev_enumerate_unref(void *e) { (void)e; return NULL; }
int udev_enumerate_scan_devices(void *e) { (void)e; return 0; }
void *udev_enumerate_get_list_entry(void *e) { (void)e; return NULL; }
int udev_enumerate_add_match_subsystem(void *e, const char *s) { (void)e; (void)s; return 0; }
int udev_enumerate_add_match_property(void *e, const char *k, const char *v) { (void)e; (void)k; (void)v; return 0; }
void *udev_list_entry_get_next(void *l) { (void)l; return NULL; }
const char *udev_list_entry_get_name(void *l) { (void)l; return NULL; }
void *udev_monitor_new_from_netlink(void *u, const char *n) { (void)u; (void)n; return &token; }
int udev_monitor_filter_add_match_subsystem_devtype(void *m, const char *s, const char *d) { (void)m; (void)s; (void)d; return 0; }
int udev_monitor_enable_receiving(void *m) { (void)m; return 0; }
int udev_monitor_get_fd(void *m) { (void)m; return -1; }
void *udev_monitor_receive_device(void *m) { (void)m; return NULL; }
void *udev_monitor_unref(void *m) { (void)m; return NULL; }
void *udev_device_new_from_syspath(void *u, const char *p) { (void)u; (void)p; return NULL; }
void *udev_device_unref(void *d) { (void)d; return NULL; }
const char *udev_device_get_action(void *d) { (void)d; return NULL; }
const char *udev_device_get_devnode(void *d) { (void)d; return NULL; }
const char *udev_device_get_subsystem(void *d) { (void)d; return NULL; }
const char *udev_device_get_property_value(void *d, const char *k) { (void)d; (void)k; return NULL; }
const char *udev_device_get_sysattr_value(void *d, const char *k) { (void)d; (void)k; return NULL; }
unsigned long udev_device_get_devnum(void *d) { (void)d; return 0; }
void *udev_device_new_from_devnum(void *u, char t, unsigned long n) { (void)u; (void)t; (void)n; return NULL; }
void *udev_device_get_parent_with_subsystem_devtype(void *d, const char *s, const char *t) { (void)d; (void)s; (void)t; return NULL; }
CEOF
    $cc -Wl,-soname,libudev.so.1 -o "$d/libudev.so.1" "$d/udev.c"
    for n in $(readelf -d "$L" | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p' | grep -vE '^lib(m|dl|pthread|rt|c)\.so|ld-linux|^libasound|^libpulse\.so|^libX11'); do
        $cc -Wl,-soname,"$n" -o "$d/$n" "$d/empty.c"
    done
}
