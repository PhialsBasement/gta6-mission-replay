/* The engine's tables and character registry laid out as read live, for the unit tests. Each builder
 * starts from a clean fake memory, so a test says which world it needs in one call. Keys are the real
 * mission keys, so the builders work against the compiled-in mission table. */
#ifndef FAKE_WORLD_H
#define FAKE_WORLD_H
#include <stdint.h>

#include "fake_memory.h"
#include "missions.h"

#define TABLE_HEAP 0x1000000000ull            /* where the fake buckets live (a heap-like address) */
#define MISSION_BUCKET 0xD10
#define MISSION_RECORD 0xD0
#define PTR_BUCKET 0x110
#define SET_BUCKET 0x90
#define FULL_KEY_LOW 0x77                     /* ctrl byte of keys ending in 0x77, like the Heist's */
#define HEIST 0xE9816D77u                     /* The Cartel Heist: completed, delegated to 88a512ae */
#define HEIST_HUB 0x88A512AEu
#define BABYSITTING 0x87EA06E1u               /* not reached: owns its location */
#define ANOTHER_LIFE 0x0044803Fu              /* no engine node */
#define BOP_PLAYED 0xCC9C15C2u                /* Behind on Payments, the variant played */
#define COMPLETED_FLAGS 0x181u                /* bits 0, 7, 8 */
#define OFFERED_FLAGS 0x101u
#define SUPPRESSED_FLAGS 0x185u               /* bit 2 as well */
#define HIDDEN_FLAGS 0x581u                   /* bits 7 and 10 */
#define ABSENT_KEY 0x12345678u
#define MISSION_ROWS 132                      /* missions.tsv: 132 keys */
#define NO_NODE_ROWS 16                       /* 16 of them without an engine node */
/* The entity pool and character registry as read live: Jason's ped at index 0, Lucia's at index 2 */
#define PED_POOL_BASE 0x1118385300ull
#define PED_STRIDE 256
#define JASON_HANDLE 0x4E20000u               /* index in the low 17 bits, generation above */
#define LUCIA_HANDLE 0x80002u
#define JASON_GEN 0x4E3FFFFu
#define LUCIA_GEN 0x9FFFFu
#define REGISTRY_BUCKET 5904
#define REGISTRY_AT (TABLE_HEAP + 0x40000)
#define POOL_AT (TABLE_HEAP + 0x50000)
#define GENS_AT (TABLE_HEAP + 0x60000)
#define LOCSTATE_AT (TABLE_HEAP + 0x70000)
#define HEIST_HANDLE 0x1F404u                 /* the Heist's location state, as read live */
#define HEIST_LOC_HASH 0x738F5BFAu
/* BoP's content object and LINDA's contact state, as read live */
#define LINDA 0x2B393413u
#define OBJECT_MAP_AT (TABLE_HEAP + 0x80000)
#define OBJECT_AT (TABLE_HEAP + 0x81000)
#define CONDITIONS_AT (TABLE_HEAP + 0x82000)
#define CONTACTS_AT (TABLE_HEAP + 0x90000)
#define LINDA_AT (TABLE_HEAP + 0x91000)
#define LINDA_STATE_AT (TABLE_HEAP + 0x92000)
#define CHARACTER_COND_VT 0xA10EE10u
#define CONTACT_COND_VT 0xA10DD80u
#define OTHER_COND_VT 0xA10DBA0u
#define STATE_VT 0xA15C690u
#define JOB_MASK 3                            /* mask bit 0: runs in the admission job (BoP's live masks) */
#define OTHER_MASK 4
#define LINDA_UNAVAILABLE "contact 2b393413 is marked unavailable (state +0x12)"
/* The marker gate's live layouts */
#define BSG 0x489055B6u                       /* Blood Sweat and Gear, delegated to e4458b5b */
#define BSG_HUB 0xE4458B5Bu
#define OTHER_HUB 0xF3CCA870u                 /* live: own location active (key = hub), no redirects */
#define RAUL 0xD30CF4AEu
#define NODES_AT (TABLE_HEAP + 0xA0000)
#define ADMIT_AT (TABLE_HEAP + 0xB0000)

extern const uint8_t HEIST_ID[16];

const MissionInfo *info(uint32_t key);

void put_header(uint32_t table, uint32_t buckets, uint64_t ptr);
void put_record(uint8_t *bucket, int slot, uint32_t key, uint32_t flags);
/* A {key, ptr} bucket of 0x110 bytes holding one entry in slot 0. */
void one_entry_bucket(uint64_t at, uint64_t key, size_t key_size, uint64_t value);
/* The enabled set and status map, each holding hash. */
void admit(uint64_t hash);
/* The Heist's mission table (flags 0x181), its content enabled, and its status entry. */
void engine_memory(void);
uint64_t heist_record(void);
/* The entity pool and the character registry, with the player's ped at player_index. */
void world_player(int player_index, uint32_t jason_gen);
/* engine_memory plus world_player, and the Heist's location state. */
void character_memory(int player_index, uint32_t jason_gen);
void put_condition(uint64_t at, uint32_t vt, uint32_t mask, const void *entries, uint32_t count,
                   size_t entries_len);
/* character_memory plus BoP cc9c15c2's content object with its live conditions, and LINDA's state. */
void admission_memory(int player_index, uint8_t linda_busy, uint32_t state_vt);

/* Adds key's record with flags to the mission table (new world when the table isn't mapped yet). */
void world_record(uint32_t key, uint32_t flags);
/* Adds key's node location state: handle 0 means inactive. */
void world_location(uint32_t key, uint32_t handle);

#endif
