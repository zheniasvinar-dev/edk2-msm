// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only PID 1 diagnostic. All filesystems here are RAM/kernel filesystems;
// no phone block device is opened or mounted.
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <unistd.h>

static int kmsg = -1;
static void report(const char *format, ...) {
  char text[1024];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  dprintf(STDOUT_FILENO, "%s\n", text);
  if (kmsg >= 0) dprintf(kmsg, "<6>%s\n", text);
}

int main(void) {
  int console;
  struct utsname name;
  struct sysinfo info;
  mkdir("/dev", 0755);
  mkdir("/proc", 0755);
  mkdir("/sys", 0755);
  mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=0755");
  mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
  mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
  console = open("/dev/console", O_RDWR);
  if (console >= 0) {
    dup2(console, STDIN_FILENO);
    dup2(console, STDOUT_FILENO);
    dup2(console, STDERR_FILENO);
    if (console > 2) close(console);
  }
  kmsg = open("/dev/kmsg", O_WRONLY);
  report("[LAUREL LINUX USERSPACE] PID=%d, initramfs active", getpid());
  if (uname(&name) == 0) report("[LAUREL LINUX] %s %s %s", name.sysname, name.release, name.machine);
  report("[LAUREL LINUX] EFI sysfs: %s", access("/sys/firmware/efi", F_OK) == 0 ? "present" : "absent");
  report("[LAUREL LINUX] ACPI tables: %s", access("/sys/firmware/acpi/tables/APIC", F_OK) == 0 ? "present" : "absent");
  for (;;) {
    if (sysinfo(&info) == 0) {
      report("[LAUREL LINUX ALIVE] uptime=%ld RAM=%llu MiB free=%llu MiB",
        info.uptime, (unsigned long long)info.totalram * info.mem_unit / (1024 * 1024),
        (unsigned long long)info.freeram * info.mem_unit / (1024 * 1024));
    }
    sleep(5);
  }
}
