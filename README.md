# QUIET HORIZON — PS2

Original PS2 exploration game built with PS2SDK.

## Photo camera and album

- Press **R2** to enter camera mode.
- Use **D-pad Left/Right** to turn the camera.
- Use **L1/R1** to change zoom.
- Press **Cross** when the viewfinder score is at least 55 to capture.
- Captures are read back from the active GS framebuffer (PSMCT32), reduced to 320×224, and stored as uncompressed 24-bit TGA files on Memory Card 0.
- Up to four photographs are stored in `/BESLES-00000QH/PHOTO00.TGA` through `PHOTO03.TGA`.
- Open the journal with **L2** to the quest/album page, then press **Cross** to view the album.
- In the viewer, use **L1/R1** for previous/next photo and **Circle** to return.
- After a successful capture, the game updates the album metadata in the normal progress save.

The photo readback uses the PS2 GS local-to-host transfer through VIF1 DMA. This code compiles in the PS2SDK build workflow; successful operation still needs to be confirmed on a PS2 or a compatible emulator with a formatted Memory Card.

## Build

GitHub Actions builds `QUIET.ELF`, packages `AUDSRV.IRX`, and creates `QUIET_HORIZON.iso`.
