// SPDX-License-Identifier: BSD-2-Clause-Patent
// PID1 for the isolated QEMU RAM-only test guest. Never installed on the phone.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void) {
  mkdir("/dev",0755);mount("devtmpfs","/dev","devtmpfs",MS_NOSUID,NULL);
  int Console=open("/dev/console",O_RDWR);
  if (Console>=0) { dup2(Console,0);dup2(Console,1);dup2(Console,2); }
  setbuf(stdout,NULL);setbuf(stderr,NULL);
  puts("[LAUREL ARM64 VM TEST START] MMIO/PMIC model, not real phone hardware");
  const char *Tests[]={"/usb-host","/pmic"};
  int Failures=0;
  for (unsigned I=0;I<2;I++) {
    pid_t Child=fork();
    if (Child==0) { execl(Tests[I],Tests[I],"all",(char*)NULL);perror("exec");_exit(127); }
    if (Child<0) { perror("fork");Failures++;continue; }
    int Status;
    if (waitpid(Child,&Status,0)<0 || !WIFEXITED(Status) || WEXITSTATUS(Status)) Failures++;
  }
  printf("[LAUREL ARM64 VM TEST %s] failures=%d\n",Failures?"FAIL":"PASS",Failures);
  fflush(NULL);reboot(RB_POWER_OFF);
  for (;;) pause();
}
