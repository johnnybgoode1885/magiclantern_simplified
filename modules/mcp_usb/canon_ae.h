/* Canon uses eighths of a stop and selectable half/third-stop increments. */
static int canon_ae_valid(int64_t value, int limit)
{
    if (value < -limit || value > limit) return 0;
    int rem = (value < 0 ? -value : value) % 8;
    return rem == 0 || (rem >= 3 && rem <= 5);
}
