#!/bin/bash
# Helper for GUI checks under Xvfb: gui-shot.sh <name>  -> /root/shots/<name>.png
mkdir -p /root/shots
DISPLAY=:99 import -window root "/root/shots/$1.png"
