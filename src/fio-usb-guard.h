/* 5D4 only. Never hold the IRQ lock during actual I/O. A capture may
 * start only between ML file mutations. This is not a Canon bus filter. */
static volatile unsigned fio_mutations, fio_usb_locked;

int fio_usb_busy(void) { return !!fio_usb_locked; }

int fio_usb_guard(int acquire)
{
    unsigned irq = cli();
    int ok = acquire ? !fio_mutations && !fio_usb_locked : !!fio_usb_locked;
    if (ok) fio_usb_locked = !!acquire;
    sei(irq);
    return ok;
}

static int fio_begin_mutation(void)
{
    unsigned irq = cli();
    int ok = !fio_usb_locked;
    if (ok) fio_mutations++;
    sei(irq);
    return ok;
}

static void fio_end_mutation(int *entered)
{
    if (*entered) {
        unsigned irq = cli();
        fio_mutations--;
        sei(irq);
    }
}

#define FIO_MUTATION_IF(condition, failure) \
    int mutating __attribute__((cleanup(fio_end_mutation))) = 0; \
    if ((condition) && !(mutating = fio_begin_mutation())) return (failure)
