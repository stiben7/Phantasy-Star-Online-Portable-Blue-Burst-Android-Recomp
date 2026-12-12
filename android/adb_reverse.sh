#!/bin/sh
# Tunnel newserv's TCP ports from the phone's localhost to this PC over USB.
for p in 9000 9001 9002 9003 9064 9100 9103 9200 9201 9202 9203 9204 9300 9500 10000 11000 11100 11101 11200 12000 12001 13000 14000; do
  adb reverse tcp:$p tcp:$p > /dev/null
done
adb reverse --list
