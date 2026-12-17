#include "../focus_marks.h"
#define CHECK_MARK(x) do { if (!(x)) return __LINE__; } while (0)
static int test_marks(void)
{
    struct focus_marks m = {0};
    volatile unsigned near_cm = 80, far_cm = 430;
    CHECK_MARK(!marks_sample(&m,0,1,10,50,200));
    CHECK_MARK(!marks_set(&m,0,200));
    CHECK_MARK(marks_sample(&m,1,1,10,50,near_cm)==80);
    CHECK_MARK(!marks_set(&m,1,65536) && !marks_set(&m,0,0));
    CHECK_MARK(marks_set(&m,0,far_cm) && !marks_set(&m,1,far_cm));
    CHECK_MARK(!*marks_hint(&m,100));
    CHECK_MARK(marks_set(&m,1,near_cm));
    CHECK_MARK(marks_hint(&m,far_cm)[3]=='A' && marks_hint(&m,near_cm)[3]=='B');
    CHECK_MARK(*marks_hint(&m,40)=='N' && *marks_hint(&m,100)=='B');
    CHECK_MARK(*marks_hint(&m,500)=='F');
    CHECK_MARK(!marks_sample(&m,1,1,10,50,0) && !*marks_hint(&m,0));
    CHECK_MARK(m.cm[0]==far_cm && m.cm[1]==near_cm);
    CHECK_MARK(marks_set(&m,1,65535) && marks_hint(&m,65535)[3]=='B');
    CHECK_MARK(*marks_hint(&m,500)=='B');
    marks_sample(&m,1,1,10,51,80);
    CHECK_MARK(!m.cm[0] && !m.cm[1] && marks_set(&m,1,100));
    marks_sample(&m,1,2,10,51,100);
    CHECK_MARK(!m.cm[1] && marks_set(&m,0,100));
    marks_sample(&m,1,2,11,51,100);
    CHECK_MARK(!m.cm[0] && marks_set(&m,0,100));
    CHECK_MARK(!marks_sample(&m,0,2,11,51,100) && !m.cm[0]);
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void) { return test_marks(); }
#endif
