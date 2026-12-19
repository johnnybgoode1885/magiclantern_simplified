/** \file
 * Entry points into the firmware image.
 *
 * These are the functions that we can call from our tasks
 * in the Canon 1.3.3 firmware for the 5D Mark IV.
 *
 */
/*
 * Copyright (C) 2019 Magic Lantern Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include <stub.h>

/* Some functions are Thumb, others are ARM. */

//-Lithiuman


/** Startup **/
/* boot-d678.c uses MAIN_FIRMWARE_ADDR directly. */
THUMB_FN(0xfe0dd4d8,  pre_cstart_func) // needed to easily patch for compacting firmware_entry and cstart regions
THUMB_FN(0xfe0dd4f8,  cstart)                 
ARM32_FN(0x80007d08,  bzero32)
THUMB_FN(0x80000f74,  create_init_task)
THUMB_FN(0xfe32cd3a,  dcache_clean)
THUMB_FN(0xfe32cde0,  icache_invalidate)
THUMB_FN(0xfe0dd710,  init_task)                    

/** Tasks **/
THUMB_FN(0x80001354, _get_task_info_by_id)
DATA_PTR(    0x4584,  current_interrupt)
DATA_PTR(    0x45a4,  current_task)
THUMB_FN(     0x5B8,  msleep)
THUMB_FN(     0x6D8,  task_create)
THUMB_FN(0x80000b84, canon_task_allocate) // FEF2B8F4 veneer, ROM body FEF2D7A8
THUMB_FN(0x80000d10, canon_task_activate) // FEF2B8EC veneer, ROM body FEF2D934
DATA_PTR(0x478c,  task_dispatch_hook)
THUMB_FN(0x80001724,  task_trampoline)

/** Interrupts **/
DATA_PTR(   0x1fa88,  isr_table_handler)                   // dispatcher at 0xfe2684f0 uses 8-byte entries
DATA_PTR(   0x1fa8c,  isr_table_param)
DATA_PTR(    0x4564,  post_isr_hook)
DATA_PTR(    0x4560,  pre_isr_hook)

/** File I/O **/
THUMB_FN(0xfe493842, _FIO_CreateFile)
THUMB_FN(0xfe493798, _FIO_OpenFile)
THUMB_FN(0xfe493c0a,  FIO_CloseFile)
THUMB_FN(0xfe493982, _FIO_ReadFile)
THUMB_FN(0xfe493afe, _FIO_WriteFile)
THUMB_FN(0xfe493a1c,  FIO_SeekSkipFile)
THUMB_FN(0xfe493adc,  FIO_SeekFile)                         // sign-extends a 32-bit offset
THUMB_FN(0xfe493aee,  FIO_SeekFile64)                       // 64-bit wrapper used by movie file code
THUMB_FN(0xfe493d90, _FIO_GetFileSize)
THUMB_FN(0xfe493cb6, _FIO_GetFileInfo)
THUMB_FN(0xfe493dd6, _FIO_GetFileSize64)
THUMB_FN(0xfe493e1c, _FIO_GetFileAttributes)
THUMB_FN(0xfe493e94, _FIO_SetFileAttributes)
THUMB_FN(0xfe4938f2, _FIO_RemoveFile)
THUMB_FN(0xfe494338, _FIO_RenameFile)
THUMB_FN(0xfe4945a4, _FIO_CreateDirectory)
THUMB_FN(0xfe494738,  FIO_Flush)                            // ctgFileRefillCache passes a filename
THUMB_FN(0xfe494c64, _FIO_FindFirstEx)
THUMB_FN(0xfe494d3a,  FIO_FindNextEx)
THUMB_FN(0xfe494bf0,  FIO_FindClose)

/** GUI **/
THUMB_FN(0xfe1718ee,  GUI_Control)
THUMB_FN(0xfe1716e0,  gui_enqueue_message)                  // GUI_Control tail call; "warning! QueueLength=%d"
THUMB_FN(0xfe4a89de,  SetGUIRequestMode)
THUMB_FN(0xfe49547c,  gui_init_end) // EndGuiInit
THUMB_FN(0xfe171748,  gui_main_task)
THUMB_FN(0xfe2907d0,  gui_massive_event_loop)               // GUI task dispatches three event fields here
DATA_PTR(0xfcfc,  gui_task_list)
DATA_PTR(0x4bd0,  gui_main_struct)

/** ASIF **/
THUMB_FN(0xfe43bd98,  SetAudioVolumeOut)                    // dispatches one volume argument to the active audio backend
THUMB_FN(0xfe43bf4e, PowerAudioOutput)                 // dispatches to PowerAudioOutput_Akm or PowerAudioOutput_Vaif
THUMB_FN(0xfe27b558, SetNextASIFADCBuffer)             // posts EV_NEXTBUFSET_ADC with buffer and size
THUMB_FN(0xfe27b2d2, canon_asif_set_next_dac_buffer)     // posts EV_NEXTBUFSET_DAC with extended buffer parameters
THUMB_FN(0xfe4f3348, ALV_SetSamplingRate)              // rate, bits per sample, channels; accepts 48000/16/2
THUMB_FN(0xfe27ac20, canon_asif_start_dma_adc)           // AudioStream start; Canon callers supply an extended argument list
THUMB_FN(0xfe27b066, canon_asif_start_dma_dac)           // posts EV_START_DMA_DAC with extended arguments
THUMB_FN(0xfe27ad46, StopASIFDMAADC)                     // posts EV_STOP_DMA_ADC with callback and context
THUMB_FN(0xfe27b1be, StopASIFDMADAC)                     // posts EV_STOP_DMA_DAC with callback and context

/** Audio **/
THUMB_FN(0xfe28a2a6,  FA_InitAudioVolumeReg)                 // AudioIC_AKM.c
THUMB_FN(0xfe28a2dc,  FA_SetAudioVolumeReg)                  // AudioIC_AKM.c
THUMB_FN(0xfe2a861c, canon_audio_ic_read_register)      // register byte and output byte pointer; SRL I2C read
THUMB_FN(0xfe2a8402, canon_audio_ic_write_commands)     // Canon command list, used for SRL I2C writes

/** Bitmap **/
// struct base fde4
DATA_PTR(    0xfdf4,  winsys_sem) // Exists, so this is not a D7+ thing as previously thought, DryOS ver instead?
DATA_PTR(    0xfdf8, _rgb_vram_info)
DATA_PTR(    0xfdfc,  bmp_vram_info)
THUMB_FN(0xfe1fd630,  XimrExe)
THUMB_FN(0xfe44d3e2,  refreshVrmsSurface)                   // "RefreshVrmsSurface Screen(%d)", calls XimrExe

/** DMA **/
// HPCopy.c reserves and releases its channel around the XDMAC transfer.
THUMB_FN(0xfe2f41f4, hpcopy_reserve)
THUMB_FN(0xfe2f4254, hpcopy_release)
THUMB_FN(0xfe26af1e, xdmac_copy_sync)
// Reserved XDMAC channel, array of {dst, src, size}, entry count (up to 8).
THUMB_FN(0xfe26b000, xdmac_copy_chain_sync)

/** Debug messages **/
THUMB_FN(     0xC14,  DryosDebugMsg)                 /* prefer the RAM version, to override it easily */
THUMB_FN(     0xe90,  dm_set_store_level)                 // DryOS dmSetStoreLevel command calls the relocated routine
THUMB_FN(     0xe48,  dm_set_print_level)                 // DryOS dmSetPrintLevel command calls the relocated routine

/** Dialog API **/
THUMB_FN(0xfe4c4c30,  dialog_redraw)
THUMB_FN(0xfe4c3508,  dialog_set_property_str)              // UpdateStroboZoomGuidance passes a string in r2

/** Dialog handlers **/
THUMB_FN(0xfe59c176,  ErrForCamera_handler)                 // ERR70, ERR80 etc (DlgErrForCamera.c, AJ_DIALOG.HANDLER_DlgErrForCamera.c)
DATA_PTR(0x11ba8,     LiveViewApp_dialog) // in StartLiveViewApp()
THUMB_FN(0xfe4024a4,  LiveViewApp_handler)
THUMB_FN(0xfe7a74da,  LiveViewWbApp_handler)                // callback passed by StartLiveViewWbShiftBracketApp
THUMB_FN(0xfe6effe8,  LiveViewLevelApp_handler)
THUMB_FN(0xfe6f0c68,  LiveViewShutterApp_handler)
THUMB_FN(0xfe47b6e0,  PlayMain_handler)                     // this should be active when reviewing a still image
THUMB_FN(0xfe29f648,  PlayMovieGuideApp_handler)            // this should be active when playing a video
THUMB_FN(0xfe6e71cc,  ShootOlcApp_handler)                  // this should be active in photo mode, outside LiveView
THUMB_FN(0xfe751238,  ErrCardForLVApp_handler)              // DlgLiveViewError.c DELETE_DIALOG_REQUEST

/** EDMAC **/
THUMB_FN(0xfe148a1a, canon_edmac_connect_read)           // checks INFO_DMAC_TYPE_READ; channel and connection
THUMB_FN(0xfe1489cc, canon_edmac_connect_write)          // checks INFO_DMAC_TYPE_WRITE; channel and connection
THUMB_FN(0xfe148b24, canon_edmac_disconnect_read)        // endpoint index; clears its routing enable bits
THUMB_FN(0xfe148bac, canon_edmac_register_complete_cbr)  // stores callback/context and enables the channel interrupt
THUMB_FN(0xfe148e40, GetEdmacAddress)                    // reads live channel address and sets its uncached alias bit
THUMB_FN(0xfe148ba0, canon_edmac_get_irq_status)         // reads the channel +0x30 word tested by the IRQ handlers
// Direct setters update hardware and Canon's register shadow. The FE148Exx
// variants below instead enqueue writes in a caller-selected context.
THUMB_FN(0xfe1472ee, canon_edmac_address_now)
THUMB_FN(0xfe14736c, canon_edmac_geometry_now)
THUMB_FN(0xfe147894, canon_edmac_flags_now)
THUMB_FN(0xfe148e54, canon_edmac_set_address)            // channel, address, register-programming context
THUMB_FN(0xfe148e7a, canon_edmac_set_geometry)           // channel, geometry, register-programming context
THUMB_FN(0xfe148f2a, canon_edmac_set_flags)              // channel, mode flags, register-programming context
THUMB_FN(0xfe149008, canon_edmac_start)                  // clears pending channel state and writes start control 1
THUMB_FN(0xfe148d8e, canon_edmac_abort)                  // requests abort and switches the channel IRQ to the abort handler

THUMB_FN(0xfe148bd0, canon_edmac_unregister_complete_cbr) // disables the interrupt and restores the default callback

/** Electronic Level **/
THUMB_FN(0xfe4b0e6e,  GUI_SetRollingPitchingLevelStatus)   // GUI_SetRollingPitchingLevelStatus Status(%d)

/** Engio **/
THUMB_FN(0xfe4e6588, _engio_write)                          // DSEngIo.c, register/value pairs ending at address 0xffffffff
THUMB_FN(0xfe4800f0, canon_get_button_swap) // GUI_GetCfnButtonSwap
THUMB_FN(0xfe480144, canon_set_button_swap) // GUI_SetCfnButtonSwap
THUMB_FN(0xfe48cd38,  shamem_read)                          // ubfx r0, r0, #0, #20; ldr r1, [0x9fe8]; ldr r0, [r0, r1]
THUMB_FN(0xfe48cd48,  shamem_write)                         // writes only to the shadow word indexed by the register address

/** Eventprocs (call by name) **/
THUMB_FN(0xfe493646,  call)

/** Live View RAW and Canon movie recording **/
THUMB_FN(0xfe20bbf2,  canon_bayer_raw_update)              // table 0xfede36e4 + 0x30; submits the Bayer frame request
THUMB_FN(0xfe124c54,  canon_4k_vram_complete)              // passed by MOV4K60P_RegisterDriverCBR to LvVram4K60p
THUMB_FN(0xfe0f4dee,  canon_4k_reader_stage_start)         // 4K stage transition table entry at 0xfeb60770
// Event procedures take an argument array. Use call("lv_save_raw", 1)
// and call("lv_set_raw_wp", tap) to select the Live View RAW path.
THUMB_FN(0xfe129ad4,  lv_save_raw_eventproc)               // FE129E9C + field 4 gives capture flag 0xB7F8
THUMB_FN(0xfe13f44e,  lv_set_raw_wp_eventproc)             // registered as lv_set_raw_wp
THUMB_FN(0xfe1c2708,  lv_unpack_raw_eventproc)            // sets Canon's 16Bit Mem1 Mode flag
THUMB_FN(0xfe129d2e,  lv_raw_dump_eventproc)               // uses the buffer and geometry getters below
THUMB_FN(0xfe129d6c,  lv_raw_dump2_eventproc)              // same source, sequential filenames
THUMB_FN(0xfe0fc548,  lv_raw_get_buffer)                   // Mem1 Address, loaded from 0x7c74
THUMB_FN(0xfe560074,  ADST_GetMemAddrArray)                // (entry, &count); locks entry until released
THUMB_FN(0xfe5600c4,  ADST_ReleaseMemAddrArray)            // (entry); unlocks the address array
THUMB_FN(0xfe20cdf4,  lv_raw_get_width)
THUMB_FN(0xfe20cdfa,  lv_raw_get_height)
THUMB_FN(0xfe20ce00,  lv_raw_get_bits_per_pixel)           // dump size uses width * height * this value / 8
THUMB_FN(0xfe20b874,  WriteEDmacBayerRawCompleteCBR)       // callback installed by BayerRawPath
THUMB_FN(0xfe242fd4,  lv_capture_register_callback)       // LvCapturePath, takes callback and context
THUMB_FN(0xfe242ff6,  lv_capture_unregister_callback)     // removes the shared dispatch entry and clears the callback
DATA_PTR(   0x14428,  lv_capture_callback)               // shared LvCapture callback slot
DATA_PTR(   0x1442c,  lv_capture_callback_context)
THUMB_FN(0xfe41ff26,  lv_set_movie_resol_eventproc)        // updates PROP_VIDEO_MODE (0x80000039) at 0x364b4
THUMB_FN(0xfe41f11a,  lv_90fps_on_eventproc)               // sets LV mode [r0+0x9c]=7, [r0+0xa0]=3
THUMB_FN(0xfe41f16a,  lv_90fps_off_eventproc)
THUMB_FN(0xfe41f6be,  lv_print_mode_eventproc)             // dumps Sht/Scan/Frame/RecFr/Zoom/Res/MRec/DZoom/Asp
THUMB_FN(0xfe4002b4,  BeginMovieRecSequence)               // Canon encoded movie path
THUMB_FN(0xfe40165a,  EndMovieRecSequence)

/** ExMem **/
THUMB_FN(0xfe4a3716,  CreateMemoryChunk)
THUMB_FN(0xfe4a41de,  CreateMemorySuite)
THUMB_FN(0xfe4a3ef8,  DeleteMemorySuite)                    // or FEA8E248?
THUMB_FN(0xfe548f80,  AllocateContinuousMemoryResource)     // m_pfContAllocMemoryCBR
THUMB_FN(0xfe548f52,  AllocateMemoryResource)               // m_pfAllocMemoryCBR
THUMB_FN(0xfe549026,  FreeMemoryResource)                   // m_pfFreeMemoryCBR
THUMB_FN(0xfe4a3d68,  GetFirstChunkFromSuite)               // or FE49AE88?
THUMB_FN(0xfe4a45e4,  GetNextMemoryChunk)
THUMB_FN(0xfe4a3b68,  GetMemoryAddressOfMemoryChunk)
THUMB_FN(0xfe485e12,  SRM_AllocateMemoryResourceFor1stJob)
THUMB_FN(0xfe488702,  SRM_FreeMemoryResourceFor1stJob)
THUMB_FN(0xfe4a3cdc,  AddMemoryChunk)
THUMB_FN(0xfe4a462a,  ConcatMemorySuite)

/** GUI timers **/
THUMB_FN(0xfe32f566,  SetHPTimerNextTick)
THUMB_FN(0xfe32f516,  SetHPTimerAfterNow)
THUMB_FN(0xfe4a8190,  SetTimerAfter)
THUMB_FN(0xfe56b89c,  StartDateTimer)                       // schedules the date timer and saves its handle
THUMB_FN(0xfe56b8dc,  CancelDateTimer)                      // cancels the stored handle and returns zero
THUMB_FN(0xfe4a8206,  CancelTimer)

/** Logging experiments **/
THUMB_FN(0xfe129c46,  dump_file)

/** MPU communication **/
// 5D4 has two mpu_send functions, each with own ring buffer.
// no idea how they're used yet, possibly related to secondary digic?
THUMB_FN(0xfe292f12,  mpu_send)                             // "dwSize < TXBD_DATA_SIZE"
DATA_PTR(   0x3300c,  mpu_send_ring_buffer)                 // ring buffer used in mpu_send
DATA_PTR(    0x7a2c,  mpu_send_ring_buffer_tail)            // ring buffer index incremented in mpu_send
//
// This second one seems limited to shorter messages, it's % 5 not % 0x32
//THUMB_FN(0xfe292f7a,  mpu_send)                             // "dwSize < TXBD_DATA_SIZE"

DATA_PTR(    0x7a48,  mpu_recv_cbr)                         // InitializeIntercom installs this callback
DATA_PTR(   0x32ecc,  mpu_recv_ring_buffer)                 // SIO3_ISR receive helper, 80 entries
DATA_PTR(    0x7a24,  mpu_recv_ring_buffer_tail)            // receive helper advances this index modulo 80
THUMB_FN(0xfe441982,  mpu_recv)                             // callback passed by the InitializeIntercom wrapper

/** Making the card bootable **/
DATA_PTR(0x9444,  sd_device)

/** Memory allocation **/
THUMB_FN(0x80004aaa, _AllocateMemory)
THUMB_FN(0x80004c44, _FreeMemory)
THUMB_FN(0x80004954,  GetMemoryInformation)
THUMB_FN(0x80004928,  GetSizeOfMaxRegion)
THUMB_FN(0x80006190, _alloc_dma_memory)
THUMB_FN(0x800061bc, _free_dma_memory)
THUMB_FN(0xfe34a8e8, _malloc)
THUMB_FN(0xfe34a91e, _free)

/** Memory info **/
THUMB_FN(0xfe28ed10,  memmap_info)                         // memmap shell command
THUMB_FN(0xfe2a4e30,  malloc_info)
THUMB_FN(0xfe2e7474,  smemShowFix) // FEf3b4a4 and RAM 8c08. Loads r1/r2 before PUSH.
THUMB_FN(0xfe2a4ec8,  sysmem_info)

/** Message queues **/
/* 1.3.3 startup copies ROM FEF2A094 to RAM 0. USB reads on 2026-11-21
 * matched the first 12 bytes at these RAM entries to their ROM sources.
 * This checks relocation and entry bytes, not every queue/timeout behavior. */
THUMB_FN(    0x1BE0,  msg_queue_create)      /* CreateMessageQueue */
THUMB_FN(    0x1e2a,  msg_queue_count)       /* used in "[TASK ERROR] GetNumOfEvent" */
THUMB_FN(    0x1df4,  msg_queue_post)        /* TryPostMessageQueue */
THUMB_FN(    0x1ca0,  msg_queue_receive)     /* ReceiveMessageQueue */

/** PTP **/
// 0xfe64e6ca is MRIPC_RegisterHandler, for internal messages.
// 0xfe4405a4 registers an opcode and callback, but its third argument
// triggers a PTP event instead of passing private data to the callback.
THUMB_FN(0xfe4405a4,  ptp_5d4_add_operation)
THUMB_FN(0xfe4405d8,  ptp_5d4_remove_operation)
THUMB_FN(0xfe44060a,  ptp_5d4_find_operation)

/** Properties **/
THUMB_FN(0xfe4a5262, _prop_request_change)  /* pRequestChange */
THUMB_FN(0xfe4a5192,  prop_register_slave)  /* pRegisterSlave */
THUMB_FN(0xfe4a56ea,  prop_deliver)         /* pDeliverProperty */
THUMB_FN(0xfe4a577a, _prop_cleanup)         /* called at the end of property handlers */

/** Recursive locks **/
THUMB_FN(0x996,   CreateRecursiveLock)
THUMB_FN(0x1f10,  AcquireRecursiveLock)
THUMB_FN(0x1fd8,  ReleaseRecursiveLock)

/** ResLock **/
THUMB_FN(0xfe9fd4a8,  CreateResLockEntry)
THUMB_FN(0xfe9fd68a,  LockEngineResources)                 // EngLockEngineResources call in the resize path
THUMB_FN(0xfe9fd71e,  UnLockEngineResources)               // paired EngUnLockEngineResources call

/** Semaphores **/
THUMB_FN(     0x1d0,  create_named_semaphore)               /* CreateBinarySemaphore */
THUMB_FN(     0x33E,  give_semaphore)
THUMB_FN(     0x2C6,  take_semaphore)
THUMB_FN(     0x296,  take_semaphore_now)

/** Task info **/
// get_task_info_by_id is implemented in function_overrides.c using _get_task_info_by_id.
DATA_PTR(    0x4750,  task_max)

/** Misc **/
DATA_PTR(    0xf760,  cf_device_ptr)                        // MapPhysicToLog / RegisterClient (0xf744 + 0x1c)
THUMB_FN(0xfe4caf60,  FSUunMountDevice)                     // [FSUunMountDevice] (%#x)
// 0xfe3a2d60 is SetCfnDataToWinSystem; its third argument is a FuncNo.
// 0xfe4da384 is GetCfnDataFromPropertyModel; it takes a single GUI CFn ID.
THUMB_FN(0xfe5f3d62, _LoadCalendarFromRTC)
THUMB_FN(0xfe966068,  vsnprintf)
THUMB_FN(0xfe484d7c,  uart_printf)
