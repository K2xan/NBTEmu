#include <stdio.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
int main(int argc,char**argv){
  printf("hello from Linux-built QNX binary, cpu speed %u MHz, pid %d\n",(unsigned)(SYSPAGE_ENTRY(cpuinfo)->speed),getpid());
  return 0;
}
