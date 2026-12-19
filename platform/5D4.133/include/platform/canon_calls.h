#ifndef ML_5D4_CANON_CALLS_H
#define ML_5D4_CANON_CALLS_H

/* Private 1.3.3 core calls. See stub_abi.tsv for firmware witnesses.
 * Word results are transport types. Ignore undocumented return registers.
 * dryos.h supplies FILE, memSuite, and the target integer types. */
extern int canon_task_allocate(void (*entry)(void *), void *arg, void *stack,
                               uint32_t stack_size, uint32_t priority, uint32_t flags,
                               const char *name);
extern int canon_task_activate(int task_id);

extern int StartDateTimer(void);
extern int CancelDateTimer(void);
extern int BeginMovieRecSequence(uint32_t mode);
extern int EndMovieRecSequence(void);
extern int ConcatMemorySuite(struct memSuite *destination, struct memSuite *source,
                             uint32_t offset, uint32_t length);

extern int FSUunMountDevice(int drive);
extern int FIO_Flush(const char *path);
extern int32_t FIO_SeekFile(FILE *file, int32_t offset, int origin);
/* The compiler puts offset in r2:r3, and origin on the stack. */
extern int64_t FIO_SeekFile64(FILE *file, int64_t offset, int origin);
extern int _FIO_GetFileAttributes(const char *path, uint32_t *attributes);
extern int _FIO_SetFileAttributes(const char *path, uint32_t attributes);
extern int _FIO_GetFileSize64(const char *path, uint64_t *size);
extern int _FIO_RenameFile(const char *source, const char *destination);

extern int dump_file(char *path, uint32_t address, uint32_t length);
extern int memmap_info(void);
extern void smemShowFix(void);
extern void refreshVrmsSurface(void);
extern void shamem_write(uint32_t address, uint32_t value);
extern void mpu_send(const void *buffer, uint32_t length);

extern int ALV_SetSamplingRate(uint32_t rate, uint32_t bits, uint32_t channels);
extern int SetNextASIFADCBuffer(void *buffer, uint32_t length);
extern void PowerAudioOutput(void);
/* No scalar declarations for the three by-value ASIF frames. */

#endif
