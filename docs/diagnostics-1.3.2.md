# AirPlay 1.3.2 • Output checks

Open /diagnostics after signing in. Normal music playback is sufficient. Keep the amplifier low during troubleshooting. The page refreshes every two seconds. Each output event shows the count since boot and the latest occurrence in seconds since boot.

| Field | Meaning |
| --- | --- |
| pcm_ms | PCM queued before the next block is consumed, sampled in milliseconds |
| pcm_empty | Silent output callbacks while running with an empty PCM ring |
| tx_short / tx_error | Short I2S writes / driver return errors |
| dma_error / tx_overflow | DMA faults / TX queue overflow events delivered by the I2S driver |
| sync_skip / sync_pause | Timing corrections requested by AirPlay, in either direction |
| gain_changes | New equal-channel gain targets on the software volume path |
| test_mode / test_s | 0 off, 1 digital silence, 2 local tone and remaining seconds |

The suffix _at gives the last time in milliseconds of uptime. The counters do not capture every hardware fault. The driver event queue is finite. Physical contact problems, power noise, DAC output and amplifier behavior cannot be measured through the ESP32 web page. The RTP counters from 1.3.1 still describe incoming audio.

## Optional local checks

Disconnect AirPlay and stop other playback. Use the line output into a low-volume amplifier. Digital silence sends zeros. The 1 kHz stereo tone uses a fixed level around -30 dBFS independent of the phone volume. Turn down the amplifier before confirming. Both tests stop within about 30 seconds. Stop test ends either one early. Starting playback cancels the local test. OLED blanking is a separate two-minute switch.

The stereo volume transition lasts 25 ms. The DMA fill estimate is clamped to the buffer bounds. No pin changes. This build updates the application only on an existing receiver.
