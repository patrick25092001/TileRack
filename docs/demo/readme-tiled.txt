# README screenshot: the dwindle layout with four plugins, more occupied workspaces in the bar.
# Run: powershell -ExecutionPolicy Bypass -File tools\demo.ps1 -Script docs\demo\readme-tiled.txt
# The mouse is parked in the bottom gap (no hover focus changes, no tooltips).
reset
size 1600 900
move 800 896
wait 800
load kiloHearts kHs Gain
settle
dispatch movetoworkspacesilent 2
settle
load FabFilter Pro-C 3
settle
dispatch movetoworkspacesilent 3
settle
load FabFilter Pro-Q 4
settle
load Xfer Records Serum 2
settle
# fixed split sides (dwindle:force_split = 0 follows the mouse)
dispatch layoutmsg preselect d
load Kilohearts Faturator
settle
dispatch layoutmsg preselect l
load kiloHearts kHs Filter
settle
wait 2500
dispatch focuswindow title:Pro-Q
settle
# a few EQ bands so Pro-Q's display is not empty (clicking the display creates a band there)
click 170 360
wait 500
click 430 560
wait 500
click 650 330
wait 500
move 800 896
wait 1500
wminfo
fitinfo
shot tiled-dwindle
quit
