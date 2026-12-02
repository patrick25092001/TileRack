# README screenshot: the rack panel (routing, chain rows with bypass / mix / gain, workspaces, two mapped macros).
# Same windows as readme-tiled.txt; the macros are learned by dragging Faturator's Drive and Fuzz bars.
# Run: powershell -ExecutionPolicy Bypass -File tools\demo.ps1 -Script docs\demo\readme-rack.txt
reset
size 1600 900
move 800 896
wait 800
load kiloHearts kHs Gain
settle
dispatch bypass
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
dispatch mix 60
dispatch gain -3.5
dispatch layoutmsg preselect l
load kiloHearts kHs Filter
settle
wait 2500
wminfo
dispatch learn 1
wait 400
drag 1360 627 1425 627
wait 800
dispatch learn 2
wait 400
drag 1360 646 1410 646
wait 800
move 800 896
wait 600
dispatch learn cancel
dispatch focuswindow title:Pro-Q
settle
click 170 360
wait 500
click 430 560
wait 500
click 650 330
wait 500
move 800 896
wait 600
overlay rack
wait 1200
shot rack-panel
overlay close
wait 400
quit
