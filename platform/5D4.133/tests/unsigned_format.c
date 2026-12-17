/* Exercise the actual exported snprintf in the 5D4 EOS guest. */
static int check_unsigned_format(void)
{
    char s[100];
    snprintf(s,sizeof(s),"%u shots, %u.%u s",120u,4u,8u);
    if (strcmp(s,"120 shots, 4.8 s")) return 201;
    snprintf(s,sizeof(s),"%u %s %d %03u %08x %3u%% %-4s.",~0u,"file",
             -2147483647-1,9u,0xabcu,2u,"x");
    if (strcmp(s,"4294967295 file -2147483648 009 00000abc   2% x   .")) return 202;
    s[3]='Z';
    if (snprintf(s,3,"%02u",7u)!=2 || strcmp(s,"07") || s[3]!='Z') return 203;
    if (snprintf(s,3,"%u",1234u)!=2 || strcmp(s,"12") || s[3]!='Z') return 204;
    if (snprintf(s,0,"%u",0u)!=0 || s[0]!='1') return 205;
    if (snprintf(s,1,"%u",0u)!=0 || s[0]) return 206;
    snprintf(s,sizeof(s),"%d %s",5,"ok");
    if (strcmp(s,"5 ok")) return 207;
    return 0;
}
