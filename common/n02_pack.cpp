#include <stdlib.h>
#include <string.h>

#include "n02_pack.h"

extern "C" {
#include "lzma/LzmaEnc.h"
#include "lzma/LzmaDec.h"
}

static void* PackAlloc(ISzAllocPtr, size_t size) {
	return size ? malloc(size) : NULL;
}
static void PackFree(ISzAllocPtr, void* address) {
	free(address);
}
static const ISzAlloc g_pack_alloc = { PackAlloc, PackFree };

bool n02_pack_is_packed(const void* data, int size) {
	return data != NULL && size >= N02_PACK_HEADER_SIZE && memcmp(data, N02_PACK_MAGIC, 4) == 0;
}

long long n02_pack_raw_size(const void* data, int size) {
	if (!n02_pack_is_packed(data, size))
		return -1;
	const unsigned char* p = (const unsigned char*)data + 4 + LZMA_PROPS_SIZE;
	unsigned long long n = 0;
	for (int i = 7; i >= 0; i--)
		n = (n << 8) | p[i];
	return n > 0x7FFFFFFFULL ? -1 : (long long)n;
}

void* n02_pack(const void* raw, int rawSize, int level, int* outSize) {
	if (outSize) *outSize = 0;
	if (raw == NULL || rawSize <= 0)
		return NULL;

	// Only worth keeping if it shrinks: room for the raw size, no more.
	size_t cap = (size_t)rawSize;
	unsigned char* out = (unsigned char*)malloc(N02_PACK_HEADER_SIZE + cap);
	if (out == NULL)
		return NULL;

	CLzmaEncProps props;
	LzmaEncProps_Init(&props);
	props.level = level;
	props.reduceSize = (UInt64)rawSize; // a dictionary no bigger than the state
	props.numThreads = 1;

	SizeT propsSize = LZMA_PROPS_SIZE;
	SizeT destLen = cap;
	SRes res = LzmaEncode(out + N02_PACK_HEADER_SIZE, &destLen, (const Byte*)raw, (SizeT)rawSize,
		&props, out + 4, &propsSize, 0, NULL, &g_pack_alloc, &g_pack_alloc);
	if (res != SZ_OK || propsSize != LZMA_PROPS_SIZE) {
		free(out);
		return NULL;
	}

	memcpy(out, N02_PACK_MAGIC, 4);
	unsigned long long n = (unsigned long long)rawSize;
	for (int i = 0; i < 8; i++)
		out[4 + LZMA_PROPS_SIZE + i] = (unsigned char)(n >> (8 * i));
	if (outSize) *outSize = (int)(N02_PACK_HEADER_SIZE + destLen);
	return out;
}

void* n02_unpack(const void* data, int size, int maxRaw, int* outRawSize) {
	if (outRawSize) *outRawSize = 0;
	long long rawSize = n02_pack_raw_size(data, size);
	if (rawSize <= 0 || rawSize > maxRaw)
		return NULL;

	unsigned char* raw = (unsigned char*)malloc((size_t)rawSize);
	if (raw == NULL)
		return NULL;

	const unsigned char* p = (const unsigned char*)data;
	SizeT destLen = (SizeT)rawSize;
	SizeT srcLen = (SizeT)(size - N02_PACK_HEADER_SIZE);
	ELzmaStatus status;
	SRes res = LzmaDecode(raw, &destLen, p + N02_PACK_HEADER_SIZE, &srcLen,
		p + 4, LZMA_PROPS_SIZE, LZMA_FINISH_END, &status, &g_pack_alloc);
	// All of it, and nothing missing.
	if (res != SZ_OK || destLen != (SizeT)rawSize
			|| (status != LZMA_STATUS_FINISHED_WITH_MARK && status != LZMA_STATUS_MAYBE_FINISHED_WITHOUT_MARK)) {
		free(raw);
		return NULL;
	}
	if (outRawSize) *outRawSize = (int)rawSize;
	return raw;
}
