# ESP-IDF stand-ins for the host tests

Just enough of ESP-IDF's headers for `components/power/rest.c` to build on the PC. The
functions behind `esp_timer.h` are in `test_rest.c`: a fake timer on a fake clock, so half
an hour passes at once.
