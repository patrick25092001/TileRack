# README screenshots: the help panel's keybind list, and its About view (the legal notices).
# Run: powershell -ExecutionPolicy Bypass -File tools\demo.ps1 -Script docs\demo\readme-help.txt
reset
size 1600 900
move 800 896
wait 800
load FabFilter Pro-Q 4
settle
load Xfer Records Serum 2
settle
dispatch layoutmsg preselect d
load Kilohearts Faturator
settle
wait 1500
dispatch focuswindow title:Pro-Q
settle
overlay help
wait 1200
focusinfo
shot help
overlay close
wait 600
dispatch exec help about
wait 1200
shot about
overlay close
wait 400
quit
