#!/bin/sh
# run.sh <seconds per target> [targets...]   What has been learned stays in /corpus, findings are in /corpus/<target>-findings.
# Returns 1 when there is a finding.
seconds=$1; shift
all="feed ip_list api connection lt_utp lt_utp_stream lt_torrent_info lt_parse_magnet_uri lt_rtc_peer_conn lt_rtc_tracker_offer lt_sdp_offer lt_websocket_tracker"
jobs=${JOBS:-4}
# The sanitizer looks for leaks at the end as well, where the targets with a whole core have not ended anything.
no_leaks="$ASAN_OPTIONS:detect_leaks=0"
failed=0
for t in ${@:-$all}; do
  mkdir -p /corpus/$t /corpus/$t-findings /seeds/$t
  options="-max_total_time=$seconds -timeout=20 -rss_limit_mb=3000 -print_final_stats=1 -artifact_prefix=/corpus/$t-findings/"
  [ -f /seeds/$t.dict ] && options="$options -dict=/seeds/$t.dict"
  case $t in
    api|connection) options="$options -detect_leaks=0 -max_len=20000"; asan=$no_leaks ;;
    *) asan=$ASAN_OPTIONS ;;
  esac
  touch /tmp/begin
  i=0
  pids=""
  while [ $i -lt $jobs ]; do
    ASAN_OPTIONS=$asan /fuzz/$t $options -reload=1 /corpus/$t /seeds/$t > /tmp/$t.$i.log 2>&1 &
    pids="$pids $!"; i=$((i + 1))
  done
  bad=0
  for p in $pids; do wait $p || bad=$((bad + 1)); done
  runs=$(grep -ah 'number_of_executed_units' /tmp/$t.*.log | awk '{s += $2} END {print s + 0}')
  coverage=$(grep -ahoE 'cov: [0-9]+' /tmp/$t.*.log | awk '$2 > m {m = $2} END {print m + 0}')
  echo "$t: $runs runs, coverage $coverage, corpus $(ls /corpus/$t | wc -l), ended early $bad"
  found=$(find /corpus/$t-findings -type f -newer /tmp/begin)
  [ -n "$found" ] && { failed=1; echo "$found"; }
  if [ $bad -gt 0 ]; then
    failed=1
    for i in $(seq 0 $((jobs - 1))); do
      grep -ahE -m1 -A14 'ERROR: |runtime error|FAILED: |Assertion|assertion failed' /tmp/$t.$i.log | cut -c1-260 && break
    done
  fi
done
exit $failed
