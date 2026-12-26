# QUIET HORIZON audio data

The PS2 build generates five original looping music tracks in this folder:

- FOREST.PCM — forest zone
- WATERFALL.PCM — waterfall zone
- MOUNTAIN.PCM — mountain zone
- VILLAGE.PCM — village zone
- SUMMIT.PCM — summit zone

Format: raw unsigned 8-bit PCM, 11025 Hz, mono, no WAV header. The game reads these files on a dedicated EE audio thread and feeds audsrv's IOP ring buffer. Zone changes crossfade over approximately three seconds.

The build generates the tracks with tools/generate_audio_assets.py. This avoids bundling third-party recordings. Ambient wind/water, animal calls and surface footsteps are synthesized by the runtime audio mixer. The map chunk file is loaded before the audio thread starts so initial map I/O cannot interrupt music streaming.
