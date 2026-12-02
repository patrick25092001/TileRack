# README screenshot: a workspace in the master layout (one master on the left, two stacked windows on the right).
# Run: powershell -ExecutionPolicy Bypass -File tools\demo.ps1 -Script docs\demo\readme-master.txt
reset
size 1600 900
move 800 896
wait 800
dispatch setlayout master
settle
load Kilohearts Faturator
settle
load Xfer Records Serum 2
settle
load FabFilter Pro-C 3
settle
wait 2500
dispatch focuswindow title:Pro-C
settle
wait 1500
wminfo
fitinfo
shot master-layout
quit
