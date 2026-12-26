#pragma once
/* How fast a noise bar climbs through the picture of a VHS tape. NTSC, SP: the tape runs at
 * 33.35 mm/s, the tracks are 58 um wide and lie at 5.97 degrees, one a field (59.94 a second:
 * 33.35/59.94*sin 5.97 = 0.058 mm). If the tape runs off its speed by e, the heads wander across
 * the tracks at 33.35 mm/s*e*sin 5.97: 17 um/s at the 0.5 % the format allows. A guide that is a
 * little out of line tilts the path of the heads against the track, so they leave it in one part of
 * the picture only. With a tilt of one track (assumed) that part crosses the picture while the heads
 * wander 58 um: 3.3 s at 0.5 %, 11 s at 0.15 %. */
enum { TAPE_CROSS=167240 };                             /* ms*(e in 0.01 %) for the whole height */
/* ms for one crossing; r: random, 0 to 20. A servo that still works: 0.15 to 0.35 %. */
static int tape_cross(int r) {return TAPE_CROSS/(15+r);}
/* A speck on the tape, or a hole in its coating, lifts the head off or leaves nothing to read. The head
 * passes at pi*62 mm*29.97 - 33 mm/s = 5.8 m/s, so 100 um cost 17 us, a third of a line. The next track
 * starts 0.553 mm further back on the tape, 95 us or 1.5 lines: the same speck shows again in the next
 * field 1.5 lines lower, for as many fields as it is tracks (58 um) wide. Players hide a lost piece with
 * the line before (dropout compensator); what is left are ticks where it switches in and out. Weak
 * signal, as in a bar of bad tracking, has no fixed marks: the FM demodulator clicks at random, rarely
 * at first and then in bursts, each click bright or dark with a fading tail. The two heads differ. */
