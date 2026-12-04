// SPDX-License-Identifier: GPL-2.0
/*
 * meizu_private (RSA/SHA-1 part) - RSA-with-SHA1 image signature check.
 *
 * Reconstructed from the ROM module meizu_private.ko.  The vendor folded a
 * U-Boot style RSA/SHA-1 implementation into the module: the ROM BTF records
 *
 *   RSAPublicKey { int len; u32 n0inv; u32 n[64]; u32 rr[64]; int exponent; }
 *   HASH_CTX { const HASH_VTAB *f; u64 count; u8 buf[64]; u32 state[8]; }
 *   HASH_VTAB { init, update, final, hash, int size }
 *
 * and the exact prototypes reproduced below (section 2 of the report).  Only
 * rsa_with_sha1_verify() is exported; the rest are module-internal but keep
 * their ROM symbol names and linkage.
 */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/types.h>

#define RSA_PUBLIC_KEY_LEN	64
#define RSA_SIGNATURE_LEN	256
#define SHA1_DIGEST_SIZE	20
#define SHA1_BLOCK_SIZE		64
#define SHA1_WORKSPACE_WORDS	80

struct RSAPublicKey {
	int len;
	uint32_t n0inv;
	uint32_t n[RSA_PUBLIC_KEY_LEN];
	uint32_t rr[RSA_PUBLIC_KEY_LEN];
	int exponent;
};

typedef struct HASH_CTX {
	const struct HASH_VTAB *f;
	uint64_t count;
	uint8_t buf[SHA1_BLOCK_SIZE];
	uint32_t state[8];
} HASH_CTX;

typedef HASH_CTX SHA_CTX;

typedef struct HASH_VTAB {
	void (*init)(HASH_CTX *ctx);
	void (*update)(HASH_CTX *ctx, const void *data, int len);
	const uint8_t *(*final)(HASH_CTX *ctx);
	const uint8_t *(*hash)(const void *data, int len, uint8_t *digest);
	int size;
} HASH_VTAB;

void SHA_init(SHA_CTX *ctx);
void SHA_update(SHA_CTX *ctx, const void *data, int len);
const uint8_t *SHA_final(SHA_CTX *ctx);
const uint8_t *SHA_hash(const void *data, int len, uint8_t *digest);

static const HASH_VTAB SHA_VTAB = {
	.init = SHA_init,
	.update = SHA_update,
	.final = SHA_final,
	.hash = SHA_hash,
	.size = SHA1_DIGEST_SIZE,
};

static const uint8_t sha_zero[2] = { 0, 0 };


void SHA_init(SHA_CTX *ctx)
{
	ctx->f = &SHA_VTAB;
	ctx->count = 0;
	ctx->state[0] = 0x67452301;
	ctx->state[1] = 0xefcdab89;
	ctx->state[2] = 0x98badcfe;
	ctx->state[3] = 0x10325476;
	ctx->state[4] = 0xc3d2e1f0;
}

void SHA_update(SHA_CTX *ctx, const void *data, int len)
{
	const uint8_t *p = data;
	uint32_t i = ctx->count % SHA1_BLOCK_SIZE;

	ctx->count += len;

	while (len) {
		ctx->buf[i++] = *p++;
		len--;
		if (i == SHA1_BLOCK_SIZE) {
			uint32_t ws[SHA1_WORKSPACE_WORDS];
			uint32_t a, b, c, d, e;
			int j;

			memset(ws, 0, sizeof(ws));
			for (j = 0; j < 16; j++)
				ws[j] = be32_to_cpu(((const uint32_t *)ctx->buf)[j]);
			for (j = 16; j < SHA1_WORKSPACE_WORDS; j++)
				ws[j] = rol32(ws[j - 3] ^ ws[j - 8] ^
					      ws[j - 14] ^ ws[j - 16], 1);

			a = ctx->state[0];
			b = ctx->state[1];
			c = ctx->state[2];
			d = ctx->state[3];
			e = ctx->state[4];

			for (j = 0; j < SHA1_WORKSPACE_WORDS; j++) {
				uint32_t t;

				if (j < 20)
					t = ((b & c) | (~b & d)) + 0x5a827999;
				else if (j < 40)
					t = (b ^ c ^ d) + 0x6ed9eba1;
				else if (j < 60)
					t = ((b & c) | (b & d) | (c & d)) +
					    0x8f1bbcdc;
				else
					t = (b ^ c ^ d) + 0xca62c1d6;
				t += rol32(a, 5) + e + ws[j];
				e = d;
				d = c;
				c = rol32(b, 30);
				b = a;
				a = t;
			}

			ctx->state[0] += a;
			ctx->state[1] += b;
			ctx->state[2] += c;
			ctx->state[3] += d;
			ctx->state[4] += e;

			i = 0;
			if (!len)
				break;
		}
	}
}

const uint8_t *SHA_final(SHA_CTX *ctx)
{
	uint64_t count = ctx->count << 3;
	uint8_t byte;
	int i;

	SHA_update(ctx, "\x80", 1);
	while ((ctx->count & (SHA1_BLOCK_SIZE - 1)) !=
	       (SHA1_BLOCK_SIZE - 8))
		SHA_update(ctx, sha_zero, 1);

	for (i = 0; i < 8; i++) {
		byte = count >> (56 - 8 * i);
		SHA_update(ctx, &byte, 1);
	}

	for (i = 0; i < 5; i++) {
		uint32_t v = ctx->state[i];

		ctx->buf[4 * i + 0] = v >> 24;
		ctx->buf[4 * i + 1] = v >> 16;
		ctx->buf[4 * i + 2] = v >> 8;
		ctx->buf[4 * i + 3] = v;
	}

	return ctx->buf;
}

const uint8_t *SHA_hash(const void *data, int len, uint8_t *digest)
{
	SHA_CTX ctx;

	SHA_init(&ctx);
	SHA_update(&ctx, data, len);
	memcpy(digest, SHA_final(&ctx), SHA1_DIGEST_SIZE);

	return digest;
}

static void subtract_modulus(const struct RSAPublicKey *key, uint32_t *num)
{
	uint64_t t = 0;
	int i;

	for (i = 0; i < key->len; i++) {
		t = (uint64_t)num[i] - key->n[i] + t;
		num[i] = (uint32_t)t;
		t >>= 32;
	}
}

static void montMul(const struct RSAPublicKey *key, uint32_t *c,
		    const uint32_t *a, const uint32_t *b)
{
	int i, j;

	for (i = 0; i < key->len; i++)
		c[i] = 0;

	for (i = 0; i < key->len; i++) {
		uint64_t t, tc;
		uint32_t m;

		t = (uint64_t)a[i] * b[0] + c[0];
		m = (uint32_t)t * key->n0inv;
		tc = (t + (uint64_t)m * key->n[0]);

		for (j = 1; j < key->len; j++) {
			t = (uint64_t)a[i] * b[j] + (t >> 32) + c[j];
			tc = (tc >> 32) + (uint64_t)m * key->n[j] + (uint32_t)t;
			c[j - 1] = (uint32_t)tc;
		}

		t = (t >> 32) + (tc >> 32);
		c[key->len - 1] = (uint32_t)t;
		t >>= 32;
		if (!t)
			subtract_modulus(key, c);
	}
}

int RSA_verify(const struct RSAPublicKey *key, const uint8_t *signature,
	       const int len, const uint8_t *hash, const int hash_len)
{
	uint8_t sig[RSA_SIGNATURE_LEN];
	uint32_t a[RSA_PUBLIC_KEY_LEN];
	uint32_t b[RSA_PUBLIC_KEY_LEN];
	uint32_t c[RSA_PUBLIC_KEY_LEN];
	uint32_t *result;
	uint32_t diff;
	int i, j;

	if (hash_len != SHA1_DIGEST_SIZE)
		return -EINVAL;
	if (len != RSA_SIGNATURE_LEN)
		return -EINVAL;
	if (key->len != RSA_PUBLIC_KEY_LEN)
		return -EINVAL;
	if (key->exponent != 65537 && key->exponent != 3)
		return -EINVAL;

	memcpy(sig, signature, sizeof(sig));

	for (i = 0; i < RSA_PUBLIC_KEY_LEN; i++)
		a[i] = 0;
	for (i = 0; i < RSA_PUBLIC_KEY_LEN; i++)
		b[i] = 0;
	for (i = 0; i < RSA_PUBLIC_KEY_LEN; i++)
		c[i] = 0;

	for (i = 0; i < RSA_PUBLIC_KEY_LEN; i++)
		c[i] = be32_to_cpu(((const uint32_t *)sig)[RSA_PUBLIC_KEY_LEN - 1 - i]);

	if (key->exponent == 3) {
		montMul(key, b, c, key->rr);
		montMul(key, a, b, b);
		montMul(key, b, a, c);
		result = b;
	} else {
		montMul(key, b, c, key->rr);
		for (i = 0; i < 8; i++) {
			montMul(key, a, b, b);
			montMul(key, b, a, a);
		}
		montMul(key, a, b, c);
		result = a;
	}

	/* If the result is >= n, subtract n once. */
	for (i = key->len - 1; i >= 0; i--) {
		if (result[i] != key->n[i])
			break;
	}
	if (i < 0)
		subtract_modulus(key, result);
	else if (result[i] > key->n[i]) {
		for (j = i + 1; j < key->len; j++) {
			if (result[j] < key->n[j])
				break;
		}
		if (j == key->len)
			subtract_modulus(key, result);
	}

	/* Big-endian byte view of the 256-byte result block. */
	for (i = 0; i < (int)(sizeof(sig) / 4); i++) {
		sig[4 * i + 0] = result[i] >> 24;
		sig[4 * i + 1] = result[i] >> 16;
		sig[4 * i + 2] = result[i] >> 8;
		sig[4 * i + 3] = result[i];
	}

	diff = 0;
	for (i = 0; i < hash_len; i++)
		diff |= sig[sizeof(sig) - hash_len + i] ^ hash[i];

	return diff ? -EINVAL : 0;
}

int rsa_with_sha1_verify(const uint8_t *data, uint16_t len,
			 const struct RSAPublicKey *key,
			 const uint8_t *signature)
{
	uint8_t digest[SHA1_DIGEST_SIZE];
	SHA_CTX ctx;

	SHA_init(&ctx);
	SHA_update(&ctx, data, len);
	memcpy(digest, SHA_final(&ctx), SHA1_DIGEST_SIZE);

	return RSA_verify(key, signature, RSA_SIGNATURE_LEN, digest,
			  SHA1_DIGEST_SIZE);
}
EXPORT_SYMBOL(rsa_with_sha1_verify);
