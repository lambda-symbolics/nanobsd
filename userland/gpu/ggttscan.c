/* ggttscan: dump present GGTT PTE ranges. GGTT PTEs live at GTTMMADR + 8MB (gen8+), 8MB => 1M entries x 4K = 4GB aperture */
#include <sys/mman.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
int main(int argc,char**argv){
  int fd=open("/dev/mem",O_RDWR); if(fd<0){perror("open /dev/mem");return 1;}
  size_t len=0x800000; uint64_t pa=0x603c000000ULL+0x800000;
  volatile uint64_t *p=mmap(0,len,PROT_READ,MAP_SHARED,fd,pa);
  if(p==MAP_FAILED){perror("mmap");return 1;}
  size_t n=len/8; int inrange=0; size_t start=0; uint64_t startpa=0,prevpa=0,flags0=0; size_t cnt=0, total=0;
  for(size_t i=0;i<=n;i++){
    uint64_t e = (i<n)? p[i] : 0;
    int present = e & 1;
    uint64_t epa = e & ~0xfffULL & ((1ULL<<46)-1);
    if(present){ total++;
      if(!inrange){ inrange=1; start=i; startpa=epa; prevpa=epa; flags0=e&0xfff; cnt=1; }
      else if(epa==prevpa+0x1000 || epa==prevpa){ prevpa=epa; cnt++; }
      else { printf("ggtt %#010zx-%#010zx (%6zu pg) -> pa %#012llx.. flags %#llx\n", start*0x1000, i*0x1000, cnt,(unsigned long long)startpa,(unsigned long long)flags0);
             start=i; startpa=epa; prevpa=epa; flags0=e&0xfff; cnt=1; }
    } else if(inrange){ printf("ggtt %#010zx-%#010zx (%6zu pg) -> pa %#012llx.. flags %#llx\n", start*0x1000, i*0x1000, cnt,(unsigned long long)startpa,(unsigned long long)flags0); inrange=0; }
  }
  printf("total present PTEs: %zu\n", total);
  return 0;
}
