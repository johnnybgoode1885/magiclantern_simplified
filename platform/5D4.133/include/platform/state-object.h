#ifndef __platform_state_object_h
#define __platform_state_object_h

#define EVF_STATE (*(struct state_object *volatile *)0x7c2c)
#define EVF_STATE_MATRIX 0xfeb61934
#define EVF_READOUT_DONE 0xfe0fdd71

/* USB observation, 2026-11-21, outside LV: EVF_STATE points to an object
 * with max_inputs=21 and max_states=10. Its matrix may already be ML's RAM
 * copy; this does not verify readout callback timing or in-LV behavior. */

#endif // __platform_state_object_h
