#ifndef JP_RECORDER_H
#define JP_RECORDER_H
#include <stdint.h>
#include "ml-cbr.h"
#ifndef JP_BATCH
#define JP_ROLL
#define JP_EVENT "5d4_jp_roll_v1"
#else
#define JP_EVENT "5d4_jp_pair_v1"
#endif
enum { JP_SUBMIT=1, JP_PAGE, JP_CLOSE, JP_SUBMIT_RAW };
enum { JP_IDLE, JP_PENDING, JP_RUNNING, JP_READY, JP_CLOSING, JP_DONE, JP_DENIED, JP_PINNED };
struct jp_request { unsigned action, page, state, value[3]; };
ml_cbr_action jp_control(const char *event, void *data);
void jp_reset_queue(unsigned direct);
unsigned jp_poll(void);
void jp_record_pair(void);
int jp_export(struct jp_request *r);
int jp_dispose(void);
#endif
