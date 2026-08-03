# plot_emergency_timeline.gp — emergency events (detect, preempt, restore,
# clear) on the simulated time axis.
#
# Usage: gnuplot -e "events='...'; outfile='...'; tmax=700" plot_emergency_timeline.gp
#
# tmax matters. Over a full simulated hour the labels of twelve emergency cycles
# overlap into an unreadable block; restricted to the first few cycles the same
# plot shows the DETECT -> preempt -> restore -> CLEAR sequence clearly. Two
# legible cycles say more than twelve illegible ones.

if (!exists("events")) events = "../../results/measurements/2026-07-23_220635/events.csv"
if (!exists("outfile")) outfile = "emergency_timeline.png"
if (!exists("tmax")) tmax = 700

set datafile separator ","
set terminal pngcairo size 1200,500 font ",11"
set termoption noenhanced
set output outfile

set title "Emergency event timeline (simulated time)"
set xlabel "simulated time (s)"
set ylabel "event sequence"
unset ytics
unset key
set grid xtics
set rmargin 38
set xrange [0:tmax]

# One event per row (record index) rather than all at the same height: several
# events often share the same simulated instant — detection and the first
# preemption typically do — and would otherwise be drawn on top of each other.
# "left" justifies the text to the left of its anchor, so it extends rightwards,
# which is what the wide right margin is for.
plot events every ::1 using 2:(-$0):3 with labels left offset 1,0 notitle, \
     events every ::1 using 2:(-$0) with impulses lw 2 lc rgb "#ad1457" notitle, \
     events every ::1 using 2:(-$0) with points pt 7 ps 1.2 lc rgb "#ad1457" notitle
