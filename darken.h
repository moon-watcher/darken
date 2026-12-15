/**
 * darken.h — Darken (DARKula ENgine) Entity System
 *
 * darken-1.5.0_dev
 *
 * Full documentation: README.md
 *
 * ============================================================================
 * REQUIREMENTS -- READ THIS FIRST
 * ============================================================================
 *
 * Darken is a generic entity manager. It works on plain caller-provided storage and pointers, so it drops
 * into any C project, from small embedded targets to 64-bit workstations. It has no #include lines of its
 * own, so the including project must provide:
 *
 * 1. Fixed-width integer types (uint8_t, uint16_t, uint32_t) visible BEFORE this header, through <stdint.h>
 *    or whatever your target defines them with. They are named only in the defaults of DARKEN_INDEX_T and
 *    DARKEN_TAG_T: if the platform has no <stdint.h>, define those two yourself and no fixed-width type is
 *    needed anywhere else.
 *
 *    size_t must be visible too (<stddef.h>, <string.h> or <stdlib.h>, or the platform's equivalent): it
 *    appears in the signature of the copy function that darken_entity_migrate() takes. Darken never calls
 *    free() or memcpy() by name: you pass them as the first argument of darken_free() and
 *    darken_entity_migrate().
 *
 * 2. Standard C99 as the language baseline, with no compiler extension: the flexible array member `data[]`,
 *    designated initializers, compound literals and `inline` are all standard. Every alignment and offset
 *    comes from sizeof() alone:
 *
 *      - The entity stride is one sizeof(): a union of an object pointer and a byte array of
 *        sizeof(struct darken_entity_t) + PAYLOAD bytes. The union is padded to the pointer's alignment, so
 *        the result is the entity plus its payload rounded up to that alignment. It is a genuine compile-time
 *        constant, which DARKEN_DECLARE() needs for its array sizes.
 *      - The payload offset, used by DARKEN_ENTITY(), is sizeof(struct darken_entity_t): `owner`, the last
 *        header field, is a pointer, so the struct ends exactly where data[] starts.
 *
 *    Both assume that no header field is more strictly aligned than an object pointer (see ALIGNMENT).
 *
 * 3. DARKEN_ALLOC() and DARKEN_BIND() are compound literals, so they are expressions. DARKEN_INIT() is a
 *    plain braced initializer: valid for objects with static storage duration, but only in a declaration.
 *
 * 4. CAPACITY must satisfy 1 <= CAPACITY <= max(DARKEN_INDEX_T), and the entity stride must fit in
 *    DARKEN_INDEX_T. DARKEN_DECLARE() rejects CAPACITY == 0 at compile time (the pool array size collapses to
 *    -1) as a side effect of how the array is declared. Nothing else is checked: a real range check would
 *    need a second declaration, which would break `static DARKEN_DECLARE(...)`, and the CAPACITY of
 *    DARKEN_ALLOC() is a runtime expression. A value out of range silently truncates at runtime.
 *
 * Beyond that Darken assumes nothing about the target: pointer width, struct alignment and endianness are
 * whatever the compiler says.
 *
 * Three genuinely non-portable corners remain, all in the state-machine design (see below):
 *
 *   - Callbacks return `void *` carrying function pointers, so the code converts between `void *` and
 *     function-pointer types (`return DARKEN_DELETE;` from a `void *` function, darken_update() storing the
 *     result in a darken_state_t). ISO C does not define this; GCC and Clang accept it and warn only with
 *     -Wpedantic.
 *   - The sentinels round-trip small integers through a function-pointer type; they are only ever compared
 *     with ==, never ordered or called.
 *   - A callback that declares a typed payload parameter (`void *walk(struct player *data)`) is registered
 *     through DARKEN_STATE(), and darken_update() calls it through `void *(*)(void *)`. ISO C makes a call
 *     through an incompatible function type undefined. It works wherever every object pointer has the same
 *     size and representation, which is every mainstream ABI. Declaring the parameter as `void *data` and
 *     converting inside the callback avoids it.
 *
 * All three work in practice on any CPU with a single flat code/data address space (von Neumann). None is
 * guaranteed by the C standard, and none is safe on Harvard-architecture microcontrollers, where code and
 * data live in separate address spaces with differently-shaped pointers: there Darken is not suitable.
 *
 *
 * ============================================================================
 * CONFIGURATION -- all optional, all defaulted
 * ============================================================================
 *
 * The defaults suit 32-bit and 64-bit targets: no artificial limits, all features present. On constrained
 * 8-bit and 16-bit machines, set each type to what the target needs, before including this header:
 *
 *     #define DARKEN_INDEX_T uint8_t
 *     #define DARKEN_TAG_T   uint8_t
 *     #include "darken.h"
 *
 *   DARKEN_INDEX_T       default uint16_t
 *       Type of every index, capacity, size and stride. uint8_t caps the pool at 255 entities and can shrink
 *       the entity header, though padding may absorb the gain (it does on the 68000). The reason to switch is
 *       memory, not speed: on some constrained targets a narrower index can occasionally be a couple of
 *       cycles slower per iteration, because of the zero-extension the compiler may insert before indexing
 *       `pool[]`.
 *
 *   DARKEN_TAG_T         default uint32_t
 *       Type of the user-defined `tag` field, the fattest header member on constrained targets: uint16_t or
 *       uint8_t, or removing it entirely with DARKEN_NO_TAG, is the best single memory saving there.
 *
 *   DARKEN_NO_TAG
 *       Removes `tag` from the entity header entirely. Any code that then touches entity->tag fails to
 *       compile, which is the intended feedback.
 *
 *   DARKEN_NO_DESTROY
 *       Removes the `destroy` callback field from the entity header, and the destroy calls from
 *       darken_entity_delete(), darken_update() and darken_reset(). It saves one function pointer per entity.
 *       This is a semantic change: without it an entity has no cleanup hook, and DARKEN_DELETE simply deletes
 *       it. Any code that then touches entity->destroy fails to compile, which is the intended feedback.
 *
 * ----------------------------------------------------------------------------
 * ALIGNMENT
 * ----------------------------------------------------------------------------
 *
 * The payload type used with DARKEN_DATA() must not need stricter alignment than an object pointer, which is
 * the alignment of struct darken_entity_t, or the payloads of later entities are misaligned. Conversely, the
 * stride and DARKEN_ENTITY() require that no header field is more strictly aligned than an object pointer: a
 * 64-bit DARKEN_TAG_T on a target with 4-byte pointers and 8-byte alignment for 64-bit integers breaks that,
 * so use a narrower type there, or DARKEN_NO_TAG. Every default configuration respects both rules.
 *
 *
 * ============================================================================
 * Entities and ctx
 * ============================================================================
 *
 * An entity is a header followed by its payload, the flexible array member `data[]`. Entities live in the
 * caller-provided storage block, `stride` bytes apart: darken_init() walks the block once to give each one
 * its permanent address, and `pool[]`, a flat array of pointers, gives O(1) access by index. An entity never
 * moves; only its pointer inside `pool[]` does, so a raw pointer into entity->data stays valid while the
 * entity is reordered.
 *
 * The ctx needs the same guarantee: darken_init() stores its address in every entity's ->owner, so the
 * darken_t must already sit at its final address before darken_init() runs and stay there. Do not build one
 * on the stack and return it by value: every ->owner would dangle. Build it in place, or pass a `darken_t *`.
 *
 * `pool[]` holds two zones:
 *
 *    [ active entities ][   free slots    ]
 *    0                 size               capacity
 *
 *   - Active [0, size): updated by darken_update(), iterated in reverse by DARKEN_FOREACH, created with
 *     DARKEN_SPAWN() and deleted freely.
 *   - Free [size, capacity): slots not assigned to an entity. DARKEN_SPAWN() takes the next entity from here,
 *     and a deleted entity's slot goes back here.
 *
 * Nothing initializes or clears update, destroy or tag: an entity from DARKEN_SPAWN() may still hold the
 * values of its previous occupant, so set every field you rely on after each spawn.
 *
 * WARNING -- update == NULL is a hard crash, not a no-op. darken_update() calls every active entity's
 * ->update with no NULL check, because that branch would cost cycles for every entity on every frame. An
 * entity whose ->update was never assigned makes the engine jump to address 0: a segfault on hosted targets,
 * a crash or reset on bare metal. Assign ->update right after every DARKEN_SPAWN().
 *
 *
 * ============================================================================
 * Update / lifecycle control -- state machine
 * ============================================================================
 *
 * Signature: void *callback(void *data)      (darken_state_t is the matching function-pointer type)
 *
 * A callback receives only the entity's payload, never the entity handle: recover it with DARKEN_ENTITY(data)
 * when you need it (to read tag, say). One with exactly that signature is assigned and compared directly
 * (`e->update = walk;`). One that declares the payload with its real type, `void *walk(struct player *data)`,
 * is a different function type: register it with DARKEN_STATE(). darken_update() reads update()'s return
 * value and drives the lifecycle:
 *
 *     DARKEN_CONTINUE: stay active, keep the same update callback
 *     DARKEN_DELETE:   call destroy (if set, and unless DARKEN_NO_DESTROY), then delete the entity
 *     (anything else): treated as a new update callback pointer; installed as entity->update for next frame
 *
 *     void *player_walk(struct player *data)
 *     {
 *         data->x++;
 *
 *         if (should_stop(data))
 *             return player_stop;
 *
 *         if (should_die(data))
 *             return DARKEN_DELETE;
 *
 *         return DARKEN_CONTINUE;
 *     }
 *
 *     e->update = DARKEN_STATE(player_walk);
 *     e->destroy = DARKEN_STATE(player_on_death);
 *
 * `destroy` has the same type and the same (data)-only convention as `update`. Its return value is ignored
 * (by convention, return DARKEN_CONTINUE). It must not mutate the ctx's pool zones: deleting, spawning or
 * reordering entities from inside it corrupts the swap state and the iteration the engine relies on. That
 * holds on every path that calls it: darken_reset(), darken_entity_delete() and the DARKEN_DELETE branch of
 * darken_update(). With DARKEN_NO_DESTROY there is no `destroy` field and none of these paths calls anything.
 */

#ifndef DARKEN_H
#define DARKEN_H

// Darken includes nothing: uint8_t / uint16_t / uint32_t and size_t must be visible before this point
// (see the requirements at the top of this file).

/* ============================================================================
 * CONFIGURATION
 * ============================================================================ */

// DARKEN_INDEX_T -- internal index/capacity/size/stride type. Default uint16_t.
#ifndef DARKEN_INDEX_T
#define DARKEN_INDEX_T uint16_t
#endif

// tag -- user-defined identification/categorization field. DARKEN_NO_TAG removes it from the header.
#ifdef DARKEN_NO_TAG
#define _DARKEN_TAG_DECL
#else
#ifndef DARKEN_TAG_T
#define DARKEN_TAG_T uint32_t
#endif
#define _DARKEN_TAG_DECL DARKEN_TAG_T tag;
#endif

// destroy -- user-defined cleanup callback. DARKEN_NO_DESTROY removes it from the header.
#ifdef DARKEN_NO_DESTROY
#define _DARKEN_DESTROY_DECL
#else
#define _DARKEN_DESTROY_DECL darken_state_t destroy;
#endif

// Callback type: a state is a plain function `void *state(void *data)`. The returned `void *` is one of the
// two sentinels below or the next state function. The parameter list is spelled out so the type is a full
// prototype, never an unprototyped `()`.
typedef void *(*darken_state_t)(void *data);

typedef struct darken_entity_t *darken_entity_t;

typedef struct darken_t
{
    darken_entity_t *pool;  // Pointer array to entities in the ctx's storage block
    unsigned char *storage; // Pointer to the contiguous memory block where entities are allocated
    DARKEN_INDEX_T capacity;
    DARKEN_INDEX_T size;
    DARKEN_INDEX_T stride;
} darken_t;

// _DARKEN_DESTROY_DECL and _DARKEN_TAG_DECL already include their own trailing `;` when the field is present
// and expand to nothing at all when it is not (DARKEN_NO_DESTROY, DARKEN_NO_TAG). That is why no `;` follows
// them in the struct below: one would either double up into `;;` or stand alone as an empty declaration,
// which the standard does not guarantee.
//
// `owner`, a pointer, is the last header field on purpose: no other field is more strictly aligned than a
// pointer, so the struct ends exactly where data[] starts. That makes sizeof(struct darken_entity_t) the
// payload offset (DARKEN_ENTITY() relies on it) and keeps the stride a multiple of every header field's
// alignment.
struct darken_entity_t
{
    DARKEN_INDEX_T slot;   // Private: Index in the ctx's pool array
    darken_state_t update; // User-defined update callback
    _DARKEN_DESTROY_DECL   // User-defined destroy callback
    _DARKEN_TAG_DECL       // User-defined tag for identification or categorization
    darken_t *owner;       // Private: Pointer to the owning ctx

    unsigned char data[];  // Payload
};

// Calls destroy() on `ENTITY` if one is set, and compiles to nothing when DARKEN_NO_DESTROY is defined. It is
// a macro because darken_update() and darken_reset() make that call from inside the block they pass to
// DARKEN_FOREACH(), and a preprocessor directive inside a macro argument is undefined. Under
// DARKEN_NO_DESTROY it still mentions `ENTITY`, so a loop body that holds only this call raises no
// unused-variable warning.
#ifdef DARKEN_NO_DESTROY
#define _DARKEN_MAYBE_DESTROY(ENTITY) ((void)(ENTITY))
#else
#define _DARKEN_MAYBE_DESTROY(ENTITY) \
    if ((ENTITY)->destroy)            \
        (ENTITY)->destroy((ENTITY)->data); 
#endif

/* ============================================================================
 * CALLBACKS
 * ============================================================================ */

// A callback whose payload parameter has a real type, `void *walk(struct player *data)`, is not a
// `void *(*)(void *)`, so the compiler rejects it (before GCC 14, warns) when it is assigned or compared
// directly. DARKEN_STATE() converts it to darken_state_t. It is a plain cast: nothing checks that the
// function really has that type.
//
//     e->update = DARKEN_STATE(walk);
//     e->destroy = DARKEN_STATE(on_death);
//     if (e->update == DARKEN_STATE(walk)) ...      // comparisons need the cast too
//
// A callback declared as `void *walk(void *data)` needs none of this. The sentinels below are built with
// DARKEN_STATE() as well. The cast itself is always valid C; what ISO C leaves undefined is the later call
// through the converted type (see the requirements at the top of this file).
#define DARKEN_STATE(FN) ((darken_state_t)(FN))

// Sentinel return values for update() callbacks. Any other value is the next update callback. The sentinels
// are only ever compared with ==.
#define DARKEN_CONTINUE DARKEN_STATE(1)
#define DARKEN_DELETE DARKEN_STATE(0)

/* ============================================================================
 * STORAGE: allocate, declare, bind, initialize, free
 * ============================================================================ */

// ENTITY STRIDE. DARKEN_ALLOC() and DARKEN_DECLARE() get the stride of one entity from a single sizeof(): a
// union of an object pointer and a byte array of sizeof(struct darken_entity_t) + PAYLOAD bytes. The union is
// padded to the pointer's alignment, so the result is the entity plus its payload rounded up to that
// alignment, and every entity starts aligned for the pointers it contains. A byte array is used because
// struct darken_entity_t ends in a flexible array member and cannot be a member of another type. PAYLOAD must
// be at least 1: a zero-length array is not valid C.
//
// Dynamic allocation: ALLOC is malloc(), or another allocator with its signature `void *alloc(size)`
// (calloc() takes two arguments and does not fit). The blocks are released with darken_free(), to which you
// pass the matching free function, free() for malloc():
//     darken_t m = DARKEN_ALLOC(malloc, 5, sizeof(struct MyComponent));
//     if (!m.pool || !m.storage) return;
//     darken_init(&m);
//     ...
//     darken_free(free, &m);
//
// ALLOC is expanded as `(ALLOC)(size)`, so it must name a real function: the parentheses stop a function-like
// macro of the same name from expanding, which matters where malloc() is a macro (SGDK: pass MEM_alloc here,
// and MEM_free to darken_free()).
//
// ALLOC must hand back memory aligned for struct darken_entity_t: guaranteed for malloc() on a hosted
// implementation, not for a hand-rolled pool allocator on a freestanding target, where DARKEN_DECLARE()'s
// static storage, aligned by this header, is the safer choice.
//
// DARKEN_ALLOC() does not handle allocation failure or partial allocation cleanup, and it performs no
// compile-time validation of CAPACITY and the stride (see the requirements at the top of this file).
#define DARKEN_ALLOC(ALLOC, CAPACITY, PAYLOAD)                                                                                                                      \
    (darken_t)                                                                                                                                                      \
    {                                                                                                                                                               \
        .pool = (ALLOC)((CAPACITY) * sizeof(darken_entity_t)),                                                                                                      \
        .storage = (ALLOC)((CAPACITY) * sizeof(union { struct darken_entity_t *_darken_align; unsigned char bytes[sizeof(struct darken_entity_t) + (PAYLOAD)]; })), \
        .capacity = (DARKEN_INDEX_T)(CAPACITY),                                                                                                                     \
        .stride = (DARKEN_INDEX_T)sizeof(union { struct darken_entity_t *_darken_align; unsigned char bytes[sizeof(struct darken_entity_t) + (PAYLOAD)]; }),        \
    }

// Frees the pool and storage blocks of a DARKEN_ALLOC() with the function you pass first, which must pair
// with the allocator (free() for malloc()) and, like ALLOC, is passed by name: where free is a function-like
// macro (SGDK) pass the function behind it (MEM_free). Never use it on a DARKEN_DECLARE() ctx, whose storage
// is static.
//
// It only releases memory: it does not call destroy() or reset the ctx, which must not be used afterwards. It
// is also the right cleanup for a DARKEN_ALLOC() that failed halfway, since free(NULL) does nothing.
static inline void darken_free(void (*free_fn)(void *), darken_t *ctx)
{
    free_fn(ctx->pool);
    free_fn(ctx->storage);
}

// Static storage declaration (stack or global):
//     DARKEN_DECLARE(storage, 5, sizeof(struct MyComponent));
//     static DARKEN_DECLARE(storage, 5, sizeof(struct MyComponent));
//     darken_t m = DARKEN_BIND(storage);
//     darken_init(&m);
//
// CAPACITY and the computed stride must fit in DARKEN_INDEX_T; the caller keeps both in range
// (see the requirements at the top of this file).
//
// The byte block sits in a union with an object-pointer member purely to give the block a pointer's
// alignment, which ordinary C union layout guarantees with no compiler attribute. Every later entity is a
// multiple of that alignment away from the first, so the whole block stays aligned.
//
// It expands to a single declaration, so it can be prefixed with `static`, used at file scope, or nested in a
// larger declaration. Reach the storage through DARKEN_BIND() / DARKEN_INIT(): the raw byte block lives in
// `.block.bytes`.
#define DARKEN_DECLARE(NAME, CAPACITY, PAYLOAD)                                                                                                                          \
    struct                                                                                                                                                               \
    {                                                                                                                                                                    \
        DARKEN_INDEX_T capacity;                                                                                                                                         \
        DARKEN_INDEX_T stride;                                                                                                                                           \
        darken_entity_t pool[(CAPACITY) ? (CAPACITY) : -1];                                                                                                              \
        union                                                                                                                                                            \
        {                                                                                                                                                                \
            struct darken_entity_t *_darken_align;                                                                                                                       \
            unsigned char bytes[(CAPACITY) * sizeof(union { struct darken_entity_t *_darken_align; unsigned char bytes[sizeof(struct darken_entity_t) + (PAYLOAD)]; })]; \
        } block;                                                                                                                                                         \
    } NAME = {                                                                                                                                                           \
        .capacity = (DARKEN_INDEX_T)(CAPACITY),                                                                                                                          \
        .stride = (DARKEN_INDEX_T)sizeof(union { struct darken_entity_t *_darken_align; unsigned char bytes[sizeof(struct darken_entity_t) + (PAYLOAD)]; }),             \
    }

// Static/global initialization with compile-time constants. It is a plain braced initializer, valid for
// objects with static storage duration but only in a declaration; in expression contexts (assignment,
// function argument) use DARKEN_BIND():
//     static DARKEN_DECLARE(storage, 5, sizeof(struct MyComponent));
//     static darken_t world = DARKEN_INIT(storage);
#define DARKEN_INIT(STORAGE)                                                                                            \
    {                                                                                                                   \
        .pool = (STORAGE).pool,                                                                                         \
        .storage = (STORAGE).block.bytes,                                                                               \
        .capacity = (DARKEN_INDEX_T)(sizeof((STORAGE).pool) / sizeof(darken_entity_t)),                                 \
        .stride = (DARKEN_INDEX_T)(sizeof((STORAGE).block.bytes) / (sizeof((STORAGE).pool) / sizeof(darken_entity_t))), \
    }

// Runtime binding: locals, reassignment, any expression context.
#define DARKEN_BIND(NAME)              \
    (darken_t)                         \
    {                                  \
        .pool = (NAME).pool,           \
        .storage = (NAME).block.bytes, \
        .capacity = (NAME).capacity,   \
        .stride = (NAME).stride,       \
    }

// Walks the storage block once and hands each pool slot its permanent address, ->slot and ->owner. Only
// ->slot and ->owner track an entity afterwards: slot i does not live at storage offset i*stride.
//
// It must only be called on unused storage, or after darken_reset() when the current population is
// intentionally being discarded. It does not call destroy() for the entities already in the ctx.
static inline void darken_init(darken_t *ctx)
{
    ctx->size = 0;
    DARKEN_INDEX_T i = ctx->capacity;
    unsigned char *storage = ctx->storage;

    while (i--)
    {
        ctx->pool[i] = (darken_entity_t)storage;
        ctx->pool[i]->owner = ctx;
        ctx->pool[i]->slot = i;

        storage += ctx->stride;
    }
}

/* ============================================================================
 * ENTITIES: spawn, access, iterate
 * ============================================================================ */

// Spawns an entity from the free zone. Returns it, or 0 if there are no free slots. It may hold garbage from
// a previous occupant: set every field you rely on (update, destroy, tag, data), and always assign ->update
// before the next darken_update() (see "Entities and ctx" at the top of this file).
#define DARKEN_SPAWN(CTX) ((CTX)->size < (CTX)->capacity ? (CTX)->pool[(CTX)->size++] : 0)

// Declares a typed pointer to an entity's data payload.
#define DARKEN_DATA(TYPE, VAR, ENTITY) TYPE *VAR = (TYPE *)(ENTITY)->data;

// Recovers the entity handle from a pointer to the beginning of its data[] payload (callbacks only receive
// data). data[] starts exactly sizeof(struct darken_entity_t) bytes into the entity
// (see the requirements at the top of this file); sizeof() avoids <stddef.h> and needs no null-pointer
// arithmetic.
#define DARKEN_ENTITY(DATA) ((darken_entity_t)((unsigned char *)(DATA) - sizeof(struct darken_entity_t)))

// Zone membership tests. ENTITY is evaluated several times: pass no expression with side effects.
#define DARKEN_ENTITY_IS_ACTIVE(ENTITY) ((ENTITY)->slot < (ENTITY)->owner->size)
#define DARKEN_ENTITY_IS_FREE(ENTITY) (!DARKEN_ENTITY_IS_ACTIVE(ENTITY))

// Zone sizes, so callers need not do the size/capacity math by hand.
#define DARKEN_COUNT_ACTIVE(CTX) ((CTX)->size)
#define DARKEN_COUNT_FREE(CTX) ((DARKEN_INDEX_T)((CTX)->capacity - (CTX)->size))

// Iterates over all active entities in REVERSE order (size-1 down to 0), binding each one to `_entity`. It is
// a statement, not an expression, so it has no value.
//
// The index-based form is deliberate. A pointer-walking loop only wins when CODE is a plain expression; when
// CODE is a function call, as in darken_update(), the callee clobbers the loop registers anyway and both
// forms cost the same cycles, while the index form reserves fewer registers. On 32/64-bit compilers both
// generate identical code.
//
// The loop variables are _index, _pool and _entity. Nesting two loops is fine, but the inner one shadows the
// outer names: copy the outer _entity into a local before the inner loop.
//
// Deleting the visited entity from inside CODE is safe and cheap: it swaps with the last active slot, which
// the loop has already passed. Deleting a *different* entity is subtler. If its slot is greater than the
// current loop index, nothing is revisited. If it is lower, the entity that was at size-1 lands in a position
// the loop has not reached yet and is visited a second time this frame: not a bug, but a callback that
// advances an internal timer will advance it twice.
#define DARKEN_FOREACH(CTX, CODE)                    \
    do                                               \
    {                                                \
        DARKEN_INDEX_T _index = (CTX)->size;         \
        darken_entity_t *_pool = (CTX)->pool;        \
                                                     \
        while (_index--)                             \
        {                                            \
            darken_entity_t _entity = _pool[_index]; \
            CODE;                                    \
        }                                            \
    } while (0)

/* ============================================================================
 * FUNCTIONS
 * ============================================================================ */

// Swaps two entities in their owners' pool arrays. They may belong to the same ctx or to different ones: each
// entity is exchanged with the pool slot it occupies in its own owner, and ->owner and ->slot follow. It
// takes the entities rather than (ctx, i, j), so a mismatched ctx or a stale index cannot be passed.
//
// Returns 1 if the two entities were exchanged, 0 if they are the same entity and there was nothing to do.
//
// Across two ctx's only the bookkeeping moves, never the memory: each entity keeps living in the storage
// block it was initialized from. Do not darken_free() or darken_init() either ctx while one of its entities
// sits in the other ctx's pool (swap them back first), and remember that the two ctx's payload strides may
// differ.
static inline DARKEN_INDEX_T darken_entity_swap(darken_entity_t e1, darken_entity_t e2)
{
    if (e1 == e2)
        return 0;

    darken_t *ctx1 = e1->owner;
    darken_t *ctx2 = e2->owner;
    DARKEN_INDEX_T i = e1->slot;
    DARKEN_INDEX_T j = e2->slot;

    ctx1->pool[i] = e2;
    ctx2->pool[j] = e1;
    e1->slot = j;
    e2->slot = i;
    e1->owner = ctx2;
    e2->owner = ctx1;

    return 1;
}

// Deletes an active entity, calling destroy() first if one is set and DARKEN_NO_DESTROY is not defined.
// destroy() must not mutate the ctx's pool zones while it runs (see the state machine at the top of this
// file).
//
// Returns 1 if the entity was active and has been deleted, 0 if it was already free (nothing happens).
static inline DARKEN_INDEX_T darken_entity_delete(darken_entity_t entity)
{
    if (DARKEN_ENTITY_IS_FREE(entity))
        return 0;

    _DARKEN_MAYBE_DESTROY(entity);
    darken_entity_swap(entity, entity->owner->pool[--entity->owner->size]);

    return 1;
}

// Migrates `entity` from its current ctx into `dst`, copying its bytes with the function you pass first,
// WITHOUT calling destroy(). Returns the entity as it now lives in `dst`, or 0 if `dst` is full or is the
// entity's own ctx.
//
//     darken_entity_t moved = darken_entity_migrate(memcpy, e, &other);
//
// The function is memcpy(), or anything with its signature
// `void *copy(void *to, const void *from, size_t count)`; its return value is ignored. It is called only when
// the transfer goes ahead, and its two buffers never overlap. Pass it by name, like ALLOC: where memcpy is a
// function-like macro the bare name is not expanded, and where its signature differs (SGDK's returns void and
// takes a u16 length) pass a small wrapper with memcpy's signature instead.
//
// `src` and `dst` may use different strides: exactly min(src->stride, dst->stride) bytes are copied. A
// smaller dst truncates the payload; a larger one keeps its remaining payload unchanged. The header fields
// are preserved, except slot and owner, which are updated for `dst`.
//
// An active entity is removed from `src` after the copy; a free one leaves its source slot free. Migrating a
// free entity is NOT a no-op: `dst` still gains an active entity, built from whatever recycled bytes were in
// the payload, so a mistaken call silently spends a slot on garbage.
static inline darken_entity_t darken_entity_migrate(void *(*copy_fn)(void *, const void *, size_t), darken_entity_t entity, darken_t *dst)
{
    darken_t *src = entity->owner;

    if (src == dst || dst->size >= dst->capacity)
        return 0;

    darken_entity_t moved = dst->pool[dst->size];
    copy_fn(moved, entity, src->stride < dst->stride ? src->stride : dst->stride);
    moved->slot = dst->size++;
    moved->owner = dst;

    if (DARKEN_ENTITY_IS_ACTIVE(entity))
        darken_entity_swap(entity, src->pool[--src->size]);

    return moved;
}

// Calls update() on every active entity, in reverse order, and acts on what each one returns. DARKEN_CONTINUE
// is tested first, as it is by far the most common result and keeps the callback; DARKEN_DELETE calls
// destroy() (if any, unless DARKEN_NO_DESTROY) and deletes the entity, and anything else becomes the entity's
// next update() callback
// (see the state machine at the top of this file).
static inline void darken_update(darken_t *ctx)
{
    DARKEN_FOREACH(ctx, {
        darken_state_t state = _entity->update(_entity->data);

        if (state == DARKEN_CONTINUE)
            continue;

        if (state != DARKEN_DELETE)
        {
            _entity->update = state;
            continue;
        }

        _DARKEN_MAYBE_DESTROY(_entity);
        darken_entity_swap(_entity, ctx->pool[--ctx->size]);
    });
}

// Calls destroy() on every active entity, then drops the whole pool back to the free zone (size = 0). It does
// NOT re-run darken_init(): ->slot, ->owner and the pool's mapping to storage stay as they were, and entities
// created afterwards start from the same free-zone position holding whatever their slot's previous occupant
// left, so reassign every field you care about on each spawn. destroy() must not mutate the ctx's pool zones
// during the reset (see the state machine at the top of this file).
static inline void darken_reset(darken_t *ctx)
{
    DARKEN_FOREACH(ctx, _DARKEN_MAYBE_DESTROY(_entity));
    ctx->size = 0;
}

#endif // DARKEN_H
