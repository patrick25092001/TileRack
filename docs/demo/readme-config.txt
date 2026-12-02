# README screenshot: the built-in config editor (syntax highlighting, an unsaved mistake, the live error list).
# NEVER save here (no CTRL+S): the editor edits the real %APPDATA%\TileRack\tilerack.conf. ESCAPE discards the edit.
# The editor's header shows the config file's full path (with the Windows user name): redact it in the image
# (tools\readme-images.ps1 -Redact).
# Run: powershell -ExecutionPolicy Bypass -File tools\demo.ps1 -Script docs\demo\readme-config.txt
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
overlay config
wait 1200
focusinfo
# show the general / decoration sections (default file: lines 62-100) and break gaps_out (line 69)
key CTRL+HOME
wait 200
key DOWN repeat 99
wait 400
key UP repeat 31
wait 300
key END
type px
wait 1500
focusinfo
shot config-panel
key ESCAPE
wait 600
quit
