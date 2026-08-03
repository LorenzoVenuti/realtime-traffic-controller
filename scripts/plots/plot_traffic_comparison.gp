# plot_traffic_comparison.gp — traffic FLOW under the three control modes on
# the same scenario and seed. This is about the traffic, not about the
# controller's timing; see plot_jitter.gp for that.
#
# Top panel: cumulative arrivals over time — how fast each mode clears the same
# set of vehicles. Steeper is better.
# Bottom panel: distribution of per-vehicle time loss, the delay against a trip
# with no signals at all.
#
# Both panels are needed. Means alone hide the case where one mode is better
# for most vehicles and much worse for a few.
#
# Usage: gnuplot -e "trips='...'; outfile='...'" plot_traffic_comparison.gp
# (trips = CSV from scripts/extract_tripinfo_csv.sh:
#  label,id,depart,arrival,waitingTime,timeLoss,duration)

if (!exists("trips")) trips = "../../results/comparison/tripinfo.csv"
if (!exists("outfile")) outfile = "traffic_comparison.png"

set datafile separator ","
set terminal pngcairo size 1200,850 font ",11"
set termoption noenhanced
set output outfile

set multiplot layout 2,1 title "Traffic flow: fixed-time vs actuated vs real-time controller"

# ----- panel 1: cumulative arrivals -----
set title "Cumulative arrivals over time (same vehicles, same seed)"
set xlabel "simulated time (s)"
set ylabel "vehicles arrived"
set key outside top center horizontal
set grid
unset style

plot \
    trips every ::1 using (stringcolumn(1) eq "static"   ? column(4) : 1/0):(1.0) smooth cumulative \
        with steps lw 2 lc rgb "#c62828" title "fixed-time (30s/3s)", \
    trips every ::1 using (stringcolumn(1) eq "actuated" ? column(4) : 1/0):(1.0) smooth cumulative \
        with steps lw 2 lc rgb "#2e7d32" title "actuated", \
    trips every ::1 using (stringcolumn(1) eq "C-RT"     ? column(4) : 1/0):(1.0) smooth cumulative \
        with steps lw 2 lc rgb "#1565c0" title "real-time controller"

# ----- panel 2: per-vehicle time loss -----
set title "Per-vehicle time loss (delay against a free-flow trip)"
set xlabel "time loss (s)"
set ylabel "number of vehicles"
bin_width = 5
bin(x) = bin_width * floor(x / bin_width + 0.5)
set boxwidth bin_width * 0.28
set style fill solid 0.7
set key outside top center horizontal

plot \
    trips every ::1 using (stringcolumn(1) eq "static"   ? bin(column(6))-bin_width*0.3 : 1/0):(1.0) smooth freq \
        with boxes lc rgb "#c62828" title "fixed-time", \
    trips every ::1 using (stringcolumn(1) eq "actuated" ? bin(column(6))            : 1/0):(1.0) smooth freq \
        with boxes lc rgb "#2e7d32" title "actuated", \
    trips every ::1 using (stringcolumn(1) eq "C-RT"     ? bin(column(6))+bin_width*0.3 : 1/0):(1.0) smooth freq \
        with boxes lc rgb "#1565c0" title "real-time controller"

unset multiplot
