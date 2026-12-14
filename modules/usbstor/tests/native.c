/* Validate against private local ROM templates. No output of ROM data. */
#include "../msc/native.h"
#include <assert.h>
#include <stdio.h>
int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *rom = fopen(argv[1],"rb");
    assert(rom);
    unsigned offsets[] = {0xf43b30,0xf43b58,0xf43b80,0xf43bc8,0xf43bf0};
    for (unsigned i=0; i<5; ++i)
    {
        uint8_t raw[57], dst[45];
        unsigned n=i==2 ? 57 : 39, size=i==2 ? 44 : 32;
        assert(!fseek(rom,offsets[i],SEEK_SET) && fread(raw,1,n,rom)==n);
        memset(dst,0xcc,sizeof(dst));
        for (unsigned j=0; j<n; ++j)
        {
            assert(!msc_config(raw,j,dst,size));
            raw[j]^=128;
            assert(!msc_config(raw,n,dst,size));
            raw[j]^=128;
        }
        assert(!msc_config(raw,n,dst,size-1) && dst[0]==0xcc);
        assert(msc_config(raw,n,dst,size)==size && dst[size]==0xcc);
        assert(dst[1]==(i>=3 ? 7 : 2) && dst[2]==size && dst[13]==2 &&
               dst[14]==8 && dst[15]==6 && dst[16]==80);
        assert(!memcmp(raw+18,dst+18,size-18));
        assert(msc_config(raw,n,raw,n)==size && !memcmp(raw,dst,size));
    }
    fclose(rom);
    puts("Five 5D4 configurations passed, including truncation, corruption and in-place tests");
}
