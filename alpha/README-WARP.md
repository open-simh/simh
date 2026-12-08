# Simh-Alpha_Warp

This unofficial Open SIMH variant speeds up the AlphaServer 1000 4/266 (Mikasa) and DEC 3000 Model 300X simulators.

## Performance

With GCC 13.3 and the decoded instruction cache enabled on an AMD Ryzen 7 5700G, the Warp author measured about 4.8 times the original Mikasa DCL loop throughput and a 2.3-fold speedup for the DEC 3000 OSF/1 workload.

## Running the simulator

1. Build the simulator with `make alpha`.
2. Supply the firmware, ROMs and guest disk images for your machine. The example uses paths under `BIN/`. Adjust those paths in [alpha-example.ini](../alpha-example.ini) or create a separate configuration file.
3. Run `BIN/alpha alpha-example.ini`, substituting your configuration filename if needed.

## Credits

Robert M. Supnik and the Open SIMH contributors developed the SIMH Alpha simulator. MIAI-MUSIF contributed the Alpha simulator improvements.
