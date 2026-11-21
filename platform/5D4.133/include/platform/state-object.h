#ifndef __platform_state_object_h
#define __platform_state_object_h

#define EVF_STATE (*(struct state_object *volatile *)0x7c2c)
#define EVF_STATE_MATRIX 0xfeb61934
#define EVF_READOUT_DONE 0xfe0fdd71

#endif // __platform_state_object_h
