#include "../sequence.h"
#define SEQ_CHECK(x) do { if (!(x)) return __LINE__; } while (0)
static int sequence_test(void)
{
    struct photo_sequence s;
    struct seq_sample v={'A',100,19,112,40,72,0xfffffff0};
    seq_begin(&s,v,3,5000);
    seq_observe(&s,v);
    SEQ_CHECK(!s.count && s.state==SEQ_ACTIVE);
    v.file++; seq_observe(&s,v);
    v.file++; v.ms+=5040; v.tv=120; seq_observe(&s,v);
    SEQ_CHECK(s.count==2 && s.last_gap==5040 && s.worst_error==40);
    v.file++; v.ms+=4900; seq_observe(&s,v);
    SEQ_CHECK(s.state==SEQ_DONE && s.last_gap==4900 && s.worst_error==100);
    SEQ_CHECK(s.recent[2].file==20 && s.recent[1].tv==120 && s.recent[2].tv==112);
    v.file++; seq_observe(&s,v); SEQ_CHECK(s.count==3);
    seq_begin(&s,v,7,0); v.file+=2; seq_observe(&s,v);
    SEQ_CHECK(s.state==SEQ_GAP && s.count==0);
    seq_begin(&s,v,5,0); v.drive='B'; seq_observe(&s,v);
    SEQ_CHECK(s.state==SEQ_CHANGED);
    seq_begin(&s,v,5,0); v.folder++; seq_observe(&s,v);
    SEQ_CHECK(s.state==SEQ_CHANGED);
    seq_begin(&s,v,5,0); v.file--; seq_observe(&s,v); SEQ_CHECK(s.state==SEQ_GAP);
    v.file=0; seq_begin(&s,v,5,0); SEQ_CHECK(s.state==SEQ_NO_DATA);
    v.file=9999; seq_begin(&s,v,5,0); v.file=1; seq_observe(&s,v);
    SEQ_CHECK(s.state==SEQ_GAP);
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void){return sequence_test();}
#endif
