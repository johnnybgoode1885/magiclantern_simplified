#pragma once
/* Canon DCF prefix and frame number. Do not construct paths from arbitrary
 * card entries. A second prefix for the requested number is ambiguous. */
struct dark_source {
    char name[13];
    unsigned number, date;
    int ambiguous;
};
static void dark_consider(struct dark_source *s,const char *name,unsigned date,unsigned wanted)
{
    if (strlen(name)!=12 || memcmp(name+8,".CR2",4)) return;
    unsigned n=0;
    for (int i=0;i<4;i++) {
        char c=name[i],d=name[i+4];
        if (!(c=='_' || (c>='0' && c<='9') || (c>='A' && c<='Z')) || d<'0' || d>'9') return;
        n=n*10+d-'0';
    }
    if (!n || (wanted && n!=wanted)) return;
    if (s->number==n && memcmp(s->name,name,4)) s->ambiguous=1;
    if (s->number && (date<s->date || (date==s->date && n<=s->number))) return;
    if (n!=s->number) s->ambiguous=0;
    s->number=n;
    s->date=date;
    memcpy(s->name,name,13);
}
