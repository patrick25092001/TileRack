# README screenshot: the launcher open over a tiled workspace, with a fuzzy query.
# Run: powershell -ExecutionPolicy Bypass -File tools\demo.ps1 -Script docs\demo\readme-launcher.txt
reset
size 1600 900
move 800 896
wait 800
load FabFilter Pro-Q 4
settle
load Xfer Records Serum 2
settle
load Kilohearts Faturator
settle
wait 2000
dispatch focuswindow title:Pro-Q
settle
click 170 360
wait 500
click 430 560
wait 500
click 650 330
wait 500
move 800 896
wait 800
key ALT+RETURN
wait 900
type proc
wait 1200
shot launcher
key ESCAPE
wait 400
quit
