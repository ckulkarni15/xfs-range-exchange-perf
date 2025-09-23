#!/bin/bash
# trace_xfs_exchrange.sh
# Enable XFS exchange range tracepoints and stream to terminal

set -euo pipefail

TP_DIR=/sys/kernel/debug/tracing

# Ensure tracing is enabled
if [[ ! -d "$TP_DIR" ]]; then
    echo "Tracing not available. Did you mount tracefs? Try:"
    echo "  sudo mount -t tracefs tracefs /sys/kernel/debug/tracing"
    exit 1
fi

# Reset any previous filters
echo nop > $TP_DIR/current_tracer

# Disable all tracepoints first
echo > $TP_DIR/set_event

# Enable only the xfs exchrange tracepoints
for ev in xfs:xfs_exchrange_before \
           xfs:xfs_exchrange_after \
           xfs:xfs_exchrange_error \
           xfs:xfs_exchrange_prep \
           xfs:xfs_exchrange_flush \
           xfs:xfs_exchrange_mappings \
           xfs:xfs_exchrange_freshness
do
    echo $ev >> $TP_DIR/set_event
done

# Optional: filter specific PID (e.g., xfs_io_test process)
# echo $$ > $TP_DIR/set_event_pid

echo "=== Enabled XFS exchrange tracepoints ==="
cat $TP_DIR/set_event

echo
echo "=== Streaming events (press Ctrl-C to stop) ==="
echo

# Stream trace output
cat $TP_DIR/trace_pipe

