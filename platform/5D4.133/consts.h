/*
 *  5D Mark IV 1.3.3 consts
 */

/* FE26A1BC and FE26A1D6 store these exact values via FE26A5A4..AC. */
#define CARD_LED_ADDRESS            0xD20B0224
#define LEDON                       0x0D0002
#define LEDOFF                      0x0C0003

#define BR_PRE_CSTART    0xfe0a00a4 // call to function just before cstart
#define BR_CSTART        0xfe0a00fe // b.w to cstart, end of firmware_entry
#define BR_BZERO32       0xfe0dd516 // blx bzero32 in cstart
#define BR_CREATE_ITASK  0xfe0dd56a // blx create_init_task at the very end

// Constants for copying and modifying ROM code before transferring control,
// see boot-d678.c
// If you define CSTART_LEN boot logic does more complicated things and
// may save you space; this is only needed on some cams (D6 only so far).
#define FIRMWARE_ENTRY_LEN 0x140
#define CSTART_LEN 0xa0

#define MALLOC_STRUCT_ADDR 0x21750
//#define MALLOC_FREE_MEMORY (MEM(MALLOC_STRUCT + 8) - MEM(MALLOC_STRUCT + 0x1C))

#define SRM_MAX_BUF_COUNT_VIDEO_MODE 1
#define SRM_BUFFER_SIZE 0x3458000 // SRM first-job grant size

/* Canon EDMAC table FEB82484, channels 2 (Mem1) and 8 (Bayer). */
#define MEM1_WR2_EDMAC_CHANNEL_ADDR 0xd0004200
#define RAW_LV_EDMAC_CHANNEL_ADDR 0xd0026400
/* FE148A4A loads a selector offset from the first word of each 12-byte row. */
#define EDMAC_READ_ROUTES 0xFEB82960
#define EDMAC_SELECTOR_BASE 0xD0005000
#define EDMAC_CONN_TABLE_ADDR 0x9E7C // per-channel EDMAC connection table (FE1489CC/FE148A1A); static trace 2026-12-12
/* Leave SHAD_GAIN_REGISTER undefined. The 7D2 candidate 0xD0008030
 * returned zero in movie LV (ISO 100/800/125, RAW off). Its photo LV
 * scaling is unknown. Use a validated clipping peak in photo LV. */

#define DRYOS_ASSERT_HANDLER 0x4ab0 // from debug_assert function, hard to miss

#define CURRENT_GUI_MODE (*(volatile int*)0x6fc0) // FE4A8A04 reads [FE4A8D60] + 0x58

/*
 * 5D4.133: values from the original working 2023 port.
 * Mode 1 appears to be an image/quick-review state, not PLAY.
 */
#define GUIMODE_PLAY 2
#define GUIMODE_MENU 3

//address of XimrContext structure to redraw in FEATURE_VRAM_RGBA
#define XIMR_CONTEXT 0x4d1fc // see 0xfe444ff0, check setup for that call

// Use the original port's menu backing mode while Live View support is under test.
#define GUIMODE_ML_MENU GUIMODE_PLAY

// Mechanical shutter durability estimate, for the debug menu only.
#define CANON_SHUTTER_RATING 150000

#define GMT_FUNCTABLE 0xfe850ba8 // from gui_main_task
#define GMT_NFUNCS    0x7        // size of table above

/* Pointers at FE553AA0 and FE554228. FE553E94 uses STR for movie
 * manual control. FE553E7C, FE553A64..6E and FE5538E0 use STRH. */
#define LVAE_STRUCT 0x385a8
#define LVAE_MOV_M_CTRL (*(volatile uint32_t *)(LVAE_STRUCT+0x24))
#define CONTROL_BV      (*(volatile uint16_t *)(LVAE_STRUCT+0x28))
#define CONTROL_BV_TV   (*(volatile uint16_t *)(LVAE_STRUCT+0x2a))
#define CONTROL_BV_AV   (*(volatile uint16_t *)(LVAE_STRUCT+0x2c))
#define CONTROL_BV_ISO  (*(volatile uint16_t *)(LVAE_STRUCT+0x2e))
#define CONTROL_BV_ZERO (*(volatile uint16_t *)(LVAE_STRUCT+0x30))
#define LVAE_DISP_GAIN  (*(volatile uint16_t *)(LVAE_STRUCT+0x44))

/* Imac1 pool. Canon owns the completed buffer. Never expose it as a
 * writable playback destination or guess the next buffer by rotation. */
#define YUV422_LV_BUFFER_1 0x41678800
#define YUV422_LV_BUFFER_2 0x417a4800
#define YUV422_LV_BUFFER_3 0x418d0800
#define YUV422_LV_PITCH 1856
#define YUV422_LV_BUFFER_DISPLAY_ADDR 0
#define YUV422_HD_BUFFER_DMA_ADDR 0

/* GUILockTask FE49579C. TurnOn=0, MuteOn=1, TurnOff=2.
 * 0x58f4 is CurrentDispSensor, not the TFT state. */
#define GUI_TFT_STATE_ADDR 0x4c48
#define DISPLAY_IS_ON (*(const volatile unsigned *)GUI_TFT_STATE_ADDR == 0)

/* FE4E3F88 publishes EventMgr. FE2A6CB2/FE2A6CF6 set/clear SW1.
 * 0x58d8 is the separate metering flag. */
#define EVENT_MGR_SLOT 0x4e88
#define EVENT_MGR_SW1_OFFSET 0x84
#ifndef __ASSEMBLER__
extern int halfshutter_5d4(void);
#endif
#define HALFSHUTTER_PRESSED halfshutter_5d4()

/* Canon's exposure display block at 0xADA8 (literal 0xAE28 at FE48E4F0,
 * minus 0x80). FE48E1EE reads its state at +0x1C, FE48E1F6 its signed level
 * at +0x1D, the same offsets as on earlier ports. FE6FA97A clamps the level
 * to +/-96. Static trace; autoexpo agrees with Canon's exposure on a camera. */
#define AE_STATE (*(const volatile int8_t *)(0xADA8 + 0x1C))
#define AE_VALUE (*(const volatile int8_t *)(0xADA8 + 0x1D))

#define NUM_PICSTYLES 11 // 5D4: Auto + Fine Detail, 3 sharpness controls

#define AUDIO_MONITORING_HEADPHONES_CONNECTED 0
#define INFO_BTN_NAME "INFO"
#define Q_BTN_NAME "Q"

#define MIN_MSLEEP 11
#define PLAY_MODE (gui_state == GUISTATE_PLAYMENU && CURRENT_GUI_MODE == GUIMODE_PLAY)
#define MENU_MODE (gui_state == GUISTATE_PLAYMENU && CURRENT_GUI_MODE == GUIMODE_MENU)

extern int focus_confirmed_5d4(void);
#define FOCUS_CONFIRMATION focus_confirmed_5d4()
// Canon 5D IV specifications. Live View and movie compensation stop at 3 EV.
#define FASTEST_SHUTTER_SPEED_RAW 160
#define MAX_AE_EV ((lv || is_movie_mode()) ? 3 : 5)
#define FLASH_MAX_EV 3
#define FLASH_MIN_EV -3
#define COLOR_FG_NONLV 80
#define AF_BTN_HALFSHUTTER 0
#define AF_BTN_STAR 2
/* Canon MOV/MP4 writer only. ML's MLV writer keeps separate counts. */
extern int movie_5d4_frames(void);
extern unsigned int movie_5d4_bytes_low(void);
extern int movie_5d4_usage(void);
#define MVR_FRAME_NUMBER movie_5d4_frames()
#define MVR_BYTES_WRITTEN movie_5d4_bytes_low()
#define MVR_BUFFER_USAGE movie_5d4_usage()

/* Generic void module APIs cannot return an error. Save rejected
 * requests for the read-only RAW video status report. */
extern volatile unsigned int rejected_5d4_reg, rejected_5d4_writes;
extern volatile int rejected_5d4_bpp, rejected_5d4_gain;
extern volatile unsigned int rejected_5d4_dma;
