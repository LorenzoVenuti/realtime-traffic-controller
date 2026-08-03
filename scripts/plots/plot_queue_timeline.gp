# plot_queue_timeline.gp — queue length per intersection over simulated time.
# The traffic the controller is managing, not its timing behaviour.
#
# Usage: gnuplot -e "queues='...'; events='...'; outfile='...'; tmax=200" plot_queue_timeline.gp
# (queues = CSV from scripts/extract_queues.sh;
#  events = optional, the controller's events.csv, to mark emergency activity;
#  tmax = optional, cut the axis there)
#
# Set tmax when the run outlives its traffic. The standard scenario injects all
# its vehicles in the first 100 s, so a 600 s run is two thirds empty axis, and
# the part worth looking at gets squeezed into the left third.

if (!exists("queues")) queues = "../../results/comparison/queues.csv"
if (!exists("events")) events = ""
if (!exists("outfile")) outfile = "queue_timeline.png"
if (!exists("tmax")) tmax = 0

set datafile separator ","
set terminal pngcairo size 1300,650 font ",11"
set termoption noenhanced
set output outfile

set title "Queue length per intersection (simulated time)"
set xlabel "simulated time (s)"
set ylabel "queued vehicles"
set key outside top center horizontal
set grid
if (tmax > 0) { set xrange [0:tmax] }

if (events ne "") {
    stats queues every ::1 using 2 nooutput; m1 = STATS_max
    stats queues every ::1 using 3 nooutput; m2 = STATS_max
    stats queues every ::1 using 4 nooutput; m3 = STATS_max
    stats queues every ::1 using 5 nooutput; m4 = STATS_max
    qmax = (m1>m2 ? m1 : m2)
    qmax = (qmax>m3 ? qmax : m3)
    qmax = (qmax>m4 ? qmax : m4)
    ylab = qmax * 1.08
    set yrange [0:qmax*1.15]
    set label 1 "pink markers = emergency events (detail in emergency_timeline.png)" \
        at graph 0.01, graph 0.97 font ",9" tc rgb "#ad1457"

    plot \
        queues every ::1 using 1:2 with lines lw 1.5 lc rgb "#1565c0" title "incrocio1", \
        queues every ::1 using 1:3 with lines lw 1.5 lc rgb "#2e7d32" title "incrocio2", \
        queues every ::1 using 1:4 with lines lw 1.5 lc rgb "#ef6c00" title "incrocio3", \
        queues every ::1 using 1:5 with lines lw 1.5 lc rgb "#6a1b9a" title "incrocio4", \
        events every ::1 using 2:(ylab) with points pt 7 ps 0.9 lc rgb "#ad1457" notitle
} else {
    plot \
        queues every ::1 using 1:2 with lines lw 1.5 lc rgb "#1565c0" title "incrocio1", \
        queues every ::1 using 1:3 with lines lw 1.5 lc rgb "#2e7d32" title "incrocio2", \
        queues every ::1 using 1:4 with lines lw 1.5 lc rgb "#ef6c00" title "incrocio3", \
        queues every ::1 using 1:5 with lines lw 1.5 lc rgb "#6a1b9a" title "incrocio4"
}
