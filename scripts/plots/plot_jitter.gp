# plot_jitter.gp — response time over the course of the run, per task.
#
# What to look for: a healthy real-time task shows a narrow, stable band. A
# rising trend means something accumulates — and that is visible here long
# before it shows up in an average.
#
# Usage: gnuplot -e "jobs='...'; outfile='...'" plot_jitter.gp

if (!exists("jobs")) jobs = "../../results/measurements/2026-07-23_220635/jobs.csv"
if (!exists("outfile")) outfile = "jitter_timeline.png"

set datafile separator ","
set terminal pngcairo size 1200,700 font ",11"
set termoption noenhanced
set output outfile

stats jobs every ::1 using 3 nooutput
t0 = STATS_min

set title "Response time over the run (jitter)"
set xlabel "time since start of run (s)"
set ylabel "response time (ms)"
set key outside top center horizontal
set grid

plot \
    jobs every ::1 using ((column(3)-t0)/1e9):(stringcolumn(1) eq "traci_gateway"      ? column(6)/1e6 : 1/0) with points pt 7 ps 0.4 lc rgb "#1565c0" title "traci_gateway", \
    jobs every ::1 using ((column(3)-t0)/1e9):(stringcolumn(1) eq "emergency_handler"  ? column(6)/1e6 : 1/0) with points pt 7 ps 0.4 lc rgb "#c62828" title "emergency_handler", \
    jobs every ::1 using ((column(3)-t0)/1e9):(stringcolumn(1) eq "phase_planner"      ? column(6)/1e6 : 1/0) with points pt 7 ps 0.6 lc rgb "#2e7d32" title "phase_planner"
