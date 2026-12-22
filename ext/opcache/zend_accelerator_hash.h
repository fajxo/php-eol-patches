/*
   +----------------------------------------------------------------------+
   | Zend OPcache                                                         |
   +----------------------------------------------------------------------+
   | Copyright (c) 1998-2016 The PHP Group                                |
   +----------------------------------------------------------------------+
   | This source file is subject to version 3.01 of the PHP license,      |
   | that is bundled with this package in the file LICENSE, and is        |
   | available through the world-wide-web at the following url:           |
   | http://www.php.net/license/3_01.txt                                  |
   | If you did not receive a copy of the PHP license and are unable to   |
   | obtain it through the world-wide-web, please send a note to          |
   | license@php.net so we can mail you a copy immediately.               |
   +----------------------------------------------------------------------+
   | Authors: Andi Gutmans <andi@zend.com>                                |
   |          Zeev Suraski <zeev@zend.com>                                |
   |          Stanislav Malyshev <stas@zend.com>                          |
   |          Dmitry Stogov <dmitry@zend.com>                             |
   +----------------------------------------------------------------------+
*/

#ifndef ZEND_ACCELERATOR_HASH_H
#define ZEND_ACCELERATOR_HASH_H

#include "zend.h"

/*
	zend_accel_hash - is a hash table allocated in shared memory and
	distributed across simultaneously running processes. The hash tables have
	fixed sizen selected during construction by zend_accel_hash_init(). All the
	hash entries are preallocated in the 'hash_entries' array. 'num_entries' is
	initialized by zero and grows when new data is added.
	zend_accel_hash_update() just takes the next entry from 'hash_entries'
	array and puts it into appropriate place of 'hash_table'.
	Hash collisions are resolved by separate chaining with linked lists,
	however, entries are still taken from the same 'hash_entries' array.
	'key' and 'data' passed to zend_accel_hash_update() must be already
	allocated in shared memory. Few keys may be resolved to the same data.
	using indirect entries, whose 'target' points to another entry.
	Readers do not take the writer lock, so bucket heads, 'target' and
	'data' are published with release stores and read with acquire loads.
	An entry never goes back from indirect to direct. Entries and scripts
	remain allocated until restart.
	zend_accel_hash_update() requires exclusive lock, however,
	zend_accel_hash_find() does not.
*/

typedef struct _zend_accel_hash_entry zend_accel_hash_entry;

struct _zend_accel_hash_entry {
	zend_ulong             hash_value;
	char                  *key;
	zend_uint              key_length;
	/* Immutable after the entry is published, until zend_accel_hash_clean()
	 * reuses all entries during an OPcache restart (when no readers remain). */
	zend_accel_hash_entry *next;
	/* Payload of a direct entry (a script, or an include_path key which is
	 * not pointer aligned, so the kind cannot be a tag bit in 'data'). */
	zend_uintptr_t              data;
	/* Non-zero: indirect entry, address of the entry it aliases. */
	zend_uintptr_t              target;
};

/* Naturally aligned machine-word atomics. PHP before 8.1 has no
 * zend_atomic.h, so use the GCC/Clang builtins directly. Loads must not use
 * a read-modify-write operation: the storage may be mapped read-only. */
#if defined(__ATOMIC_ACQUIRE) && defined(__ATOMIC_RELEASE)
# define ZEND_ACCEL_HASH_ATOMIC_BUILTINS 1
#elif defined(__GNUC__)
# define ZEND_ACCEL_HASH_FENCE() __sync_synchronize()
#else
# define ZEND_ACCEL_HASH_FENCE() ((void)0)
#endif

static zend_always_inline zend_uintptr_t zend_accel_hash_atomic_load(const zend_uintptr_t *ptr)
{
#ifdef ZEND_ACCEL_HASH_ATOMIC_BUILTINS
	return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
#else
	zend_uintptr_t value = *(const volatile zend_uintptr_t *)ptr;
	ZEND_ACCEL_HASH_FENCE();
	return value;
#endif
}

static zend_always_inline void zend_accel_hash_atomic_store(zend_uintptr_t *ptr, zend_uintptr_t value)
{
#ifdef ZEND_ACCEL_HASH_ATOMIC_BUILTINS
	__atomic_store_n(ptr, value, __ATOMIC_RELEASE);
#else
	ZEND_ACCEL_HASH_FENCE();
	*(volatile zend_uintptr_t *)ptr = value;
#endif
}

static zend_always_inline zend_accel_hash_entry *zend_accel_hash_load_entry(const zend_uintptr_t *ptr)
{
	return (zend_accel_hash_entry *)zend_accel_hash_atomic_load(ptr);
}

static zend_always_inline void zend_accel_hash_store_entry(zend_uintptr_t *ptr, zend_accel_hash_entry *value)
{
	zend_accel_hash_atomic_store(ptr, (zend_uintptr_t)value);
}

static zend_always_inline zend_accel_hash_entry *zend_accel_hash_load_target(const zend_accel_hash_entry *entry)
{
	return (zend_accel_hash_entry *)zend_accel_hash_atomic_load(&entry->target);
}

static zend_always_inline void zend_accel_hash_store_target(zend_accel_hash_entry *entry, zend_accel_hash_entry *target)
{
	zend_accel_hash_atomic_store(&entry->target, (zend_uintptr_t)target);
}

static zend_always_inline void *zend_accel_hash_load_data(const zend_accel_hash_entry *entry)
{
	return (void *)zend_accel_hash_atomic_load(&entry->data);
}

static zend_always_inline void zend_accel_hash_store_data(zend_accel_hash_entry *entry, void *data)
{
	zend_accel_hash_atomic_store(&entry->data, (zend_uintptr_t)data);
}

/* Follows indirect entries to the direct entry at the end of the chain. */
static zend_always_inline zend_accel_hash_entry *zend_accel_hash_resolve(zend_accel_hash_entry *entry)
{
	zend_accel_hash_entry *target;

	while ((target = zend_accel_hash_load_target(entry)) != NULL) {
		entry = target;
	}
	return entry;
}

/* An entry returned by find_entry() can become indirect before the caller
 * uses it. Resolve each atomically loaded value, including newly formed chains. */
static zend_always_inline void *zend_accel_hash_entry_data(zend_accel_hash_entry *entry)
{
	return zend_accel_hash_load_data(zend_accel_hash_resolve(entry));
}

/* Enumerators skip indirect entries. A direct entry's 'data' only ever holds
 * its own payload, so it stays valid even if the entry is converted meanwhile. */
static zend_always_inline void *zend_accel_hash_direct_data(const zend_accel_hash_entry *entry)
{
	if (zend_accel_hash_load_target(entry)) {
		return NULL;
	}
	return zend_accel_hash_load_data(entry);
}

typedef struct _zend_accel_hash {
	/* Bucket heads are entry addresses. */
	zend_uintptr_t              *hash_table;
	zend_accel_hash_entry  *hash_entries;
	zend_uint               num_entries;
	zend_uint               max_num_entries;
	zend_uint               num_direct_entries;
} zend_accel_hash;

void zend_accel_hash_init(zend_accel_hash *accel_hash, zend_uint hash_size);
void zend_accel_hash_clean(zend_accel_hash *accel_hash);

zend_accel_hash_entry* zend_accel_hash_update(
		zend_accel_hash        *accel_hash,
		char                   *key,
		zend_uint               key_length,
		zend_bool               indirect,
		void                   *data);

void* zend_accel_hash_find(
		zend_accel_hash        *accel_hash,
		char                   *key,
		zend_uint               key_length);

zend_accel_hash_entry* zend_accel_hash_find_entry(
		zend_accel_hash        *accel_hash,
		char                   *key,
		zend_uint               key_length);

static inline zend_bool zend_accel_hash_is_full(zend_accel_hash *accel_hash)
{
	if (accel_hash->num_entries == accel_hash->max_num_entries) {
		return 1;
	} else {
		return 0;
	}
}

#endif /* ZEND_ACCELERATOR_HASH_H */
