# LibRaw 0.22.3

Reads the sensor's own numbers out of RAW files. From
https://github.com/LibRaw/LibRaw (tag 0.22.3), unchanged: `src`, `libraw`,
`internal` and its licences. The rest of its tree (its own build files,
samples, documentation) is not here.

Bridge Burner's CMakeLists.txt compiles it in. Nothing else is needed for it:
no JPEG, zlib or colour-management library, so DNG files compressed with lossy
JPEG or deflate are not read.

To move to a newer LibRaw: replace those three folders and the licence files
with the new release's.
