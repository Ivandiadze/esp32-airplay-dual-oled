# AirPlay 1.3.1 diagnostic build

Open /diagnostics after signing in. The page polls every two seconds. RSSI is sampled from the station on each status request. Counters accumulate since power-up and survive a pause or session change. Compare two snapshots around a glitch.

- rtp_gaps counts skipped sequence numbers when later packets arrive. A reordered packet may still arrive in time.
- rtp_recovered counts successfully decoded packets filling earlier holes.
- rtp_silence counts missing or undecodable frames replaced with zeros.
- rtp_late counts matching packets arriving after zero substitution while the ring slot still records the miss.
- rtp_dropped counts frames whose playout deadline passed after playback started. rtp_decode counts empty decoder results.
- rtp_ready / rtp_capacity is a sample of the decoded RTP ring every 32 arrivals. Audio is normally handed off immediately to the output queue. A value of one is common and does not indicate output starvation. This is not the I2S DMA queue.

Use the OLED button to compare the same passage with both panels off. Restore them manually or wait 120 seconds. Setup also cancels blanking. The setting is temporary. Firmware wiring and sound processing are unchanged.
