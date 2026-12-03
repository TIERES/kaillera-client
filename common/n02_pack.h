#ifndef N02_PACK_H
#define N02_PACK_H

// Savestate compression (Walter, 2026-12-03): a PS1 savestate is ~5 MB, and
// LZMA - 7-Zip's algorithm, common/lzma/ is its public domain SDK - takes it
// to ~25-30%. Used for Reconectar's saved points on disk (.krp) and for the
// states the Reconectar sends through WE Camp (/replays/<id>/state).
//
// A packed blob: "N02Z" + the standard .lzma format (5 bytes of properties,
// the raw size as 8 bytes little-endian, the LZMA stream) - WE Camp's Python
// reads it with lzma.decompress(blob[4:], format=lzma.FORMAT_ALONE) to serve
// the raw state to an older DLL.

#define N02_PACK_MAGIC "N02Z"
#define N02_PACK_HEADER_SIZE (4 + 5 + 8)

// Levels: the saved point is written on a thread of its own, so it takes the
// smaller size; a state sent while the game waits takes the faster one.
#define N02_PACK_LEVEL_DISK 5
#define N02_PACK_LEVEL_SEND 3

// Whether data starts like a packed blob.
bool n02_pack_is_packed(const void* data, int size);

// The raw size a packed blob says it holds, or -1 if it isn't one.
long long n02_pack_raw_size(const void* data, int size);

// Compresses raw (level 0-9). Returns a malloc()'d blob and its size, or NULL
// (no memory, or the data doesn't shrink - the caller keeps it raw).
void* n02_pack(const void* raw, int rawSize, int level, int* outSize);

// Decompresses a packed blob into a malloc()'d buffer, or NULL if it isn't
// one, is damaged, or holds more than maxRaw bytes.
void* n02_unpack(const void* data, int size, int maxRaw, int* outRawSize);

#endif
