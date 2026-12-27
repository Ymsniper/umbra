# SPDX-License-Identifier: GPL-2.0
# Rust includes subsecond event times. Prefix host messages with local receipt time.
/^\[focus\] |^\[abc\] the gain (stops learning|learns again)|^\[x11\] |^\[loop\] exited|^Umbra overlay:/ {
    print strftime("%Y-%m-%d %H:%M:%S"), $0 >> log_path
    fflush(log_path)
}
{ print; fflush() }
