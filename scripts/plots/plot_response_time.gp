# plot_response_time.gp — response time distribution per task.
#
# Usage: gnuplot -e "jobs='...'; outfile='...'" plot_response_time.gp
# (jobs.csv is written by the controller with --log-dir)

if (!exists("jobs")) jobs = "../../results/measurements/2026-07-23_220635/jobs.csv"
if (!exists("outfile")) outfile = "response_time_hist.png"

set datafile separator ","
set terminal pngcairo size 1200,800 font ",11"
set termoption noenhanced
set output outfile

set multiplot layout 3,1 title "Response time distribution per job (response = end - release)"

bin_width = 0.05
bin(x) = bin_width * floor(x / bin_width + 0.5)

tasks = "traci_gateway emergency_handler phase_planner"

do for [t in tasks] {
    set title t . " - response time (ms)"
    set xlabel "response time (ms)"
    set ylabel "number of jobs"
    set boxwidth bin_width * 0.9
    set style fill solid 0.6
    plot jobs every ::1 using (stringcolumn(1) eq t ? bin(column(6)/1e6) : 1/0):(1.0) \
         smooth freq with boxes notitle lc rgb "#2e7d32"
}

unset multiplot
