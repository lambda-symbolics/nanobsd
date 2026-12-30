/* split an acpidump -o image into one file per table */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
int main(int argc,char**argv){FILE*f=fopen(argv[1],"rb");fseek(f,0,SEEK_END);long n=ftell(f);rewind(f);
unsigned char*b=malloc(n);fread(b,1,n,f);long off=0;int k=0;
while(off+36<=n){ if(!memcmp(b+off,"RSD PTR ",8)){off+=36;continue;}
 uint32_t len=*(uint32_t*)(b+off+4); if(len<36||off+len>n){off++;continue;}
 char name[32];snprintf(name,sizeof name,"%.4s-%d.aml",b+off,k++);FILE*o=fopen(name,"wb");fwrite(b+off,1,len,o);fclose(o);
 printf("%s %u\n",name,len);off+=len;}
return 0;}
