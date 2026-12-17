#ifndef ML_PTP_5D4_H
#define ML_PTP_5D4_H

/* 5D4 1.3.3 FE31A52A..FE31A540 copies 24 bytes to the stack, loads
 * four register arguments, then tests bit zero of the callback result.
 * The transaction and all five PTP parameters occupy the stack. */
typedef int (*canon_ptp_handler)(void *, struct ptp_context *, uint32_t opcode,
                                 uint32_t session, uint32_t transaction,
                                 uint32_t p1, uint32_t p2, uint32_t p3,
                                 uint32_t p4, uint32_t p5);

extern int ptp_5d4_find_operation(uint32_t opcode, canon_ptp_handler *handler);
extern int ptp_5d4_add_operation(uint32_t opcode, canon_ptp_handler handler, int notify);
extern int ptp_5d4_remove_operation(uint32_t opcode, int notify);

#endif
