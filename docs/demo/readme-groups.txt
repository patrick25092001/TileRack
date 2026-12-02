# README screenshot: a group of three plugins as tabs next to a normal tile, and a floating window on top.
# Run: powershell -ExecutionPolicy Bypass -File tools\demo.ps1 -Script docs\demo\readme-groups.txt
reset
size 1600 900
move 800 896
wait 800
load FabFilter Pro-Q 4
settle
load FabFilter Pro-C 3
settle
dispatch togglegroup
settle
load FabFilter Saturn 2
settle
load FabFilter Pro-L 2
settle
dispatch changegroupactive 1
settle
wait 1500
dispatch focuswindow title:Pro-Q
settle
click 170 360
wait 500
click 430 560
wait 500
click 650 330
wait 500
move 800 896
wait 300
loadfloat Kilohearts Disperser
settle
wait 1500
# the floating frame is placed before the editor reports its size: centre it on its real size
dispatch centerwindow
settle
wait 1000
wminfo
fitinfo
shot groups
quit
