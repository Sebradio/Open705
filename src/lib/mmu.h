/* The MMU and the L1 caches (mmu.c). */
#ifndef MMU_H
#define MMU_H

void mmu_on(void);                      /* flat map, caches and branch prediction on */
/* back to the hand-over state: dirty lines written back, MMU, caches and
 * branch prediction off. Interrupts must be off. Harmless if already off. */
void mmu_off(void);
/* code was written to RAM through the data cache: make it what runs */
void cache_code_written(void);
int mmu_enabled(void);

/* 0xFCF00000..0xFCFFFFFF once more, as Device memory (posted writes), at
 * an address nothing else is at. Only with the MMU on (mmu_enabled()). */
#define MMU_PORTS_FAST  0x9FF00000u

#endif
