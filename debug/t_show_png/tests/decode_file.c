#include "image_loader.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc,char **argv)
{
    if (argc!=5) return 100;
    unsigned w=(unsigned)strtoul(argv[3],NULL,10),h=(unsigned)strtoul(argv[4],NULL,10);
    if ((uint64_t)w*h>640000) return 101;
    uint8_t *pixels=malloc((size_t)w*h);
    if (!pixels) return 102;
    memset(pixels,0xa5,(size_t)w*h);
    image_loader_info_t info;
    char error[160];
    image_loader_result_t result=image_loader_load_luma(argv[1],w,h,pixels,(size_t)w*h,&info,error,sizeof(error));
    printf("%d %u %u %d %zu\n",result,info.width,info.height,info.format,info.file_bytes);
    if (result!=IMAGE_LOADER_OK) {
        fprintf(stderr,"%s\n",error);
        /* Failed loads must not publish partial pixels. */
        for (size_t i=0;i<(size_t)w*h;++i) if(pixels[i]!=0xa5) return 105;
        free(pixels); return result;
    }
    FILE *out=fopen(argv[2],"wb");
    if (!out) { free(pixels); return 103; }
    bool ok=fwrite(pixels,1,(size_t)w*h,out)==(size_t)w*h;
    if (fclose(out)) ok=false;
    free(pixels);
    return ok?0:104;
}
