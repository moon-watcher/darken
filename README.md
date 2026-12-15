# Darken — DARKula ENgine Entity System

`darken.h` is a generic, single-header entity/lifecycle manager for C — target-agnostic, with no dependency on any specific platform, engine, or toolchain. It operates purely over plain caller-provided storage and pointers, so it drops into any C project, from highly constrained embedded targets to modern 64-bit workstations. No dynamic dispatch, no hidden allocations after setup, no handle tables — entities are plain pointers into a caller-provided storage block, kept dense by swap-and-pop.

Current version: **darken-1.5.0_dev**

- [Darken — DARKula ENgine Entity System](#darken--darkula-engine-entity-system)
  - [Requirements](#requirements)
  - [Configuration](#configuration)
  - [Core idea](#core-idea)
  - [The two zones](#the-two-zones)
  - [Two guarantees you can rely on](#two-guarantees-you-can-rely-on)
  - [Getting a `darken_t` — three ways](#getting-a-darken_t--three-ways)
  - [Spawning an entity](#spawning-an-entity)
  - [Update / lifecycle control](#update--lifecycle-control)
  - [Delete, migrate, swap](#delete-migrate-swap)
  - [Iterating](#iterating)
  - [API reference](#api-reference)
  - [Gotchas](#gotchas)

## Requirements

`darken.h` has **zero `#include` lines of its own**. Everything in it is built from bare C keywords, macros and `sizeof()` — no `<stddef.h>`, no `offsetof()`, no compiler-specific `__alignof__` or `__attribute__`. What's required of whoever includes it:

1. **Fixed-width integer types visible before including the header.** Darken deliberately does **not** `#include <stdint.h>` itself — the including project must provide `uint8_t`, `uint16_t`, and `uint32_t` (whichever ones the configuration you pick actually needs — see [Configuration](#configuration)), whether via a plain `#include <stdint.h>` or whatever equivalent your target already provides them through. They appear only in the defaults of `DARKEN_INDEX_T` and `DARKEN_TAG_T`: on a platform without `<stdint.h>`, define those two to types it does have before including the header, and nothing else is needed. `size_t` must be visible too (`<stddef.h>`, `<string.h>` or `<stdlib.h>`, or the platform's equivalent): it appears in the signature of the copy function that `darken_entity_migrate()` takes. Darken never calls `free()` or `memcpy()` by name: it receives them as the first argument of `darken_free()` and `darken_entity_migrate()`, with the function-pointer parameters spelled out inline rather than as new types.

2. **Standard C99 as the language baseline.** Flexible array members (the trailing `data[]` payload member), compound literals, designated initializers, and `inline` are all standard, and every function is declared `static inline` directly. No compiler extension is needed: no statement expressions, no unnamed structs, no attributes.

3. **`CAPACITY` must satisfy `1 <= CAPACITY <= max(DARKEN_INDEX_T)`, and the computed entity stride must fit in `DARKEN_INDEX_T` too.** `DARKEN_INDEX_T` defaults to `uint16_t` (65535 entities), or whatever you set it to (e.g. `uint8_t` for 255 entities). `DARKEN_DECLARE()` rejects `CAPACITY == 0` at compile time for free (as a side effect of how its storage array is sized), but can't check the upper bound without a second declaration, which would break `static DARKEN_DECLARE(...)`. `DARKEN_ALLOC()` checks neither bound, since its `CAPACITY` is an ordinary runtime value. Exceeding either limit silently truncates the stored capacity/stride at runtime rather than failing to compile. The payload size passed to `DARKEN_ALLOC()` / `DARKEN_DECLARE()` must also be at least 1 byte (a zero-length array is not valid C).

Beyond that, Darken makes no assumptions about the target: pointer width, struct alignment, and endianness are all whatever the compiler says they are for the platform it's building for. The entity stride, alignment included, comes from a single `sizeof()` of a union holding an object pointer and a byte array of `sizeof(struct darken_entity_t)` plus the payload, and the payload offset used by `DARKEN_ENTITY()` is `sizeof(struct darken_entity_t)` — never a hardcoded value, a compiler builtin, or a named integer type. Both rely on `owner`, the last header field, being a pointer, and on no header field being more strictly aligned than an object pointer.

**Three genuinely non-portable corners**, all in the state-machine design: (1) callbacks return `void *` that carries function pointers, so the code converts implicitly between `void *` and function-pointer types (`return DARKEN_DELETE;` from a `void *` function, and `darken_update()` storing the `void *` result into a `darken_state_t`); (2) the sentinel trick round-trips small integers through a function-pointer type and compares them only with `==`; (3) a callback that declares a typed payload parameter (`void *walk(struct Player *p)`) is registered with `DARKEN_STATE()` and then called through `void *(*)(void *)`, a call through an incompatible function type, which ISO C leaves undefined (a callback declared with `void *data` avoids this one). GCC and Clang accept the first two silently and warn only with `-Wpedantic`. All three are well-defined in practice on any architecture with a single flat code/data address space and one object-pointer representation — i.e. essentially every CPU anyone targets today. None is guaranteed by the C standard, and none is safe on genuine Harvard-architecture micros where code and data live in separate address spaces. If that's your target, Darken is not suitable.

The payload type used with `DARKEN_DATA()` must not require stricter alignment than `struct darken_entity_t` itself.

## Configuration

Every knob below is optional, opt-in, and defaulted for 32/64-bit targets. Nothing needs to be defined to use Darken as-is; the knobs exist for 8-bit and 16-bit targets where memory is the scarce resource.

| Macro               | Default    | Effect                                                                                                                                   |
| ------------------- | ---------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| `DARKEN_INDEX_T`    | `uint16_t` | Type of `slot`, `capacity`, `size`, and `stride`. Switch to `uint8_t` to cap the pool at 255 entities and save a byte or two per header. |
| `DARKEN_TAG_T`      | `uint32_t` | Type of the `tag` field — the single fattest header member on 8-bit targets.                                                             |
| `DARKEN_NO_TAG`     | —          | Removes `tag` entirely. Code touching `entity->tag` fails to compile — that's the intended feedback.                                     |
| `DARKEN_NO_DESTROY` | —          | Removes `destroy` entirely. Code touching `entity->destroy` fails to compile, and `DARKEN_DELETE` just deletes.                          |

`DARKEN_NO_TAG` and `DARKEN_NO_DESTROY` are semantic changes and stay explicit opt-ins on purpose.

**Alignment caveat:** `DARKEN_INDEX_T` and `DARKEN_TAG_T` both sit in the header before the `data[]` payload, and the whole layout relies on `data[]` landing at an offset that's a multiple of the struct's own alignment. That holds for any integer type up to the pointer's width on every mainstream ABI — except on targets where a 64-bit integer needs stricter alignment than a pointer. Don't set any of the three to `uint64_t` (or another type with stricter alignment than a pointer) there. `uint32_t` and below are always safe, and every default combination already respects this. The converse holds as well: the stride and `DARKEN_ENTITY()` assume that no header field is more strictly aligned than an object pointer, so a 64-bit `DARKEN_TAG_T` on a target with 4-byte pointers and 8-byte alignment for 64-bit integers is not supported (use a narrower type, or `DARKEN_NO_TAG`).

## Core idea

A `darken_t` (the **ctx**) owns an array of pointers (`pool[]`) into a fixed block of entity storage you provide. Each entity is a `struct darken_entity_t` with a flexible array member `data[]` for your own payload — so one allocation holds the entity's bookkeeping (`slot`, `update`, `owner`, and whichever of `destroy`/`tag` your configuration keeps) and your game-specific fields back to back.

The ctx keeps `pool[]` partitioned into two contiguous zones and moves entities between them purely by swapping pointers around — an entity's own address never changes, only its *position* in `pool[]` does. `darken_entity_swap()` and `darken_entity_migrate()` extend this same idea across **two different** ctx's, not just within one.

## The two zones

```text
[ active entities ][   free slots    ]
0                  size               capacity
```

| Zone   | Range              | Meaning                                                                                 |
| ------ | ------------------ | --------------------------------------------------------------------------------------- |
| Active | `[0, size)`        | Updated every frame by `darken_update()`. Visited by `DARKEN_FOREACH` in reverse order. |
| Free   | `[size, capacity)` | Unused slots. `DARKEN_SPAWN()` always takes from here.                                  |

There is no built-in "paused" zone. If your game needs a dormant/inactive set that isn't touched by `darken_update()`, keep a second, smaller `darken_t` for it and move entities in and out with `darken_entity_migrate()` — see [Delete, migrate, swap](#delete-migrate-swap).

## Two guarantees you can rely on

1. **An entity's address never moves** once `darken_init()` has run. Spawning, deleting, migrating, or swapping entities only ever reorders `pool[]`; it never relocates the storage itself. That's what makes it safe to keep a raw pointer into `entity->data` across frames.

2. **The ctx's own address must be stable too**, for the same reason: `darken_init()` bakes the address you gave it into every entity's `->owner`. A helper that builds a `darken_t` on its own stack and returns it *by value* compiles fine and silently leaves every `->owner` dangling into a dead stack frame the moment the helper returns.

```c
// WRONG — m's address dies with the function
darken_t make_pool(void)
{
    darken_t m = DARKEN_ALLOC(malloc, 8, sizeof(Enemy));
    darken_init(&m);
    return m;
}

// RIGHT — build it in its final home
void make_pool(darken_t *m)
{
    *m = DARKEN_ALLOC(malloc, 8, sizeof(Enemy));
    darken_init(m);
}
```

Neither `darken_init()`, `DARKEN_SPAWN()`, nor deletion clears `update`/`destroy`/`tag` — an entity with a recycled slot may retain values left by the previous occupant. Set every field you care about on every spawn, and **always assign `->update` before the next `darken_update()` call**: there is no NULL check on the update callback (the branch would cost cycles on every entity, every frame), so calling through an unset one is a hard crash on hosted targets and whatever your CPU does on a jump to address 0 on a bare-metal one.

## Getting a `darken_t` — three ways

```c
// Dynamic allocation
darken_t m = DARKEN_ALLOC(malloc, 5, sizeof(struct MyComponent));
darken_init(&m);
...
darken_reset(&m);
darken_free(free, &m);

// Static storage, bound at runtime
DARKEN_DECLARE(storage, 5, sizeof(struct MyComponent));
darken_t m = DARKEN_BIND(storage);
darken_init(&m);

// Static storage, bound as a compile-time constant
static DARKEN_DECLARE(storage, 5, sizeof(struct MyComponent));
static darken_t m = DARKEN_INIT(storage);
```

`DARKEN_ALLOC` and `DARKEN_BIND` expand to a `(darken_t){...}` compound literal, so they work anywhere a `darken_t` expression is legal — a declaration initializer, a plain assignment to reassign an existing variable, a function argument, and so on. `DARKEN_INIT` expands to a plain braced initializer instead: it is a valid constant initializer for objects with static storage duration in standard C, but it can only be used in a declaration — use `DARKEN_BIND` in expression contexts. `DARKEN_DECLARE()` itself expands to a single declaration, so it can be prefixed with `static` at file scope too:

```c
static DARKEN_DECLARE(storage, 32, sizeof(struct Bullet));
static darken_t world = DARKEN_INIT(storage);
```

`DARKEN_INIT` is intended for static/file-scope storage where the storage object itself has static storage duration.

`DARKEN_ALLOC()` takes an allocator compatible with the size argument it receives and returning a pointer to the allocated block. `alloc` is `malloc()` or a function with the same signature, `void *alloc(size)` (`calloc()` takes two arguments and does not fit), and it must name a real function: it is expanded as `(alloc)(size)`, and the parentheses stop a function-like macro of the same name from expanding. On a platform that defines `malloc` as a macro around its own allocator (SGDK does), pass the underlying function (`MEM_alloc` there). The blocks are released with `darken_free()`, to which you pass the matching free function: `free` for `malloc`, `MEM_free` for `MEM_alloc`. It does not handle allocation failure or partial allocation cleanup; validate `pool` and `storage` before calling `darken_init()`. It also trusts the allocator to hand back suitably-aligned memory — true for `malloc()` on a hosted implementation, not guaranteed for a hand-rolled pool allocator on a freestanding 8-bit target. `DARKEN_DECLARE()`'s static storage is aligned for you regardless.

## Spawning an entity

```c
darken_entity_t e = DARKEN_SPAWN(&m);

if (!e) return;

e->update = DARKEN_STATE(enemy_walk);
e->destroy = DARKEN_STATE(enemy_on_death); // omit if built with DARKEN_NO_DESTROY
e->tag = ENEMY;                            // omit if built with DARKEN_NO_TAG

DARKEN_DATA(struct MyComponent, data, e);

data->hp = 10;
```

`DARKEN_STATE()` is needed for callbacks that declare a typed payload parameter; for one declared `void *name(void *data)`, `e->update = name;` is enough (see [Update / lifecycle control](#update--lifecycle-control)). A freshly spawned entity may be a recycled storage slot. Initialize every field your entity actually needs, including clearing anything you do not want inherited from the previous occupant — and assign `->update` before the next frame's `darken_update()`, or see the crash note above.

## Update / lifecycle control

```c
void *player_walk(struct Player *p)
{
    p->x++;

    if (should_stop(p))
        return player_stop;   // installs a new callback for NEXT frame

    if (should_die(p))
        return DARKEN_DELETE; // destroy() runs (if set), then the entity dies

    return DARKEN_CONTINUE;   // stay active, same callback
}
```

`darken_update()` reads the return value and drives the lifecycle for you:

| Return            | Effect                                                                          |
| ----------------- | ------------------------------------------------------------------------------- |
| `DARKEN_CONTINUE` | Stay active, keep the same `update`                                             |
| `DARKEN_DELETE`   | Call `destroy` (if set, and unless `DARKEN_NO_DESTROY`), then delete the entity |
| anything else     | Treated as a new `update` callback, installed for next frame                    |

The callback only ever receives the payload, never the entity handle — recover it with `DARKEN_ENTITY(data)` if you need to touch `tag`. The payload parameter can be declared with its real type, as above, or as `void *` with a typed local (`struct Player *p = data;`).

**Registering a callback.** `darken_state_t` is `void *(*)(void *)`. A callback declared exactly that way (`void *player_walk(void *data)`) is assigned and compared directly: `e->update = player_walk;`. One that declares a typed payload parameter is a different function type, so convert it with `DARKEN_STATE()`, a plain cast to `darken_state_t`:

```c
e->update = DARKEN_STATE(player_walk);
e->destroy = DARKEN_STATE(player_on_death);

if (e->update == DARKEN_STATE(player_walk))    // comparisons need the cast too
    ...
```

Without the cast the compiler reports incompatible pointer types (a warning before GCC 14; an error from GCC 14 and in recent Clang). The cast itself is valid C. What ISO C leaves undefined is the later call through `void *(*)(void *)` into a function that declares a different pointer type; it works wherever all object pointers share one representation, which covers every mainstream ABI, and declaring the parameter as `void *` avoids it entirely. The two sentinels are built with `DARKEN_STATE()` as well, and are only ever compared with `==`.

`destroy` uses the same `darken_state_t` callback type and the same `(data)` argument convention as `update`. Its return value is always ignored (by convention, return `DARKEN_CONTINUE`) — `darken_reset()` and `darken_entity_delete()` only ever call it for its side effects. With `DARKEN_NO_DESTROY` there is no `destroy` field and none of these calls happens.

`destroy` must not mutate the ctx's pool zones. Deleting, spawning, migrating, or swapping entities from inside a `destroy` callback will corrupt the swap state and iteration that the engine relies on. This applies to every path that invokes `destroy`: `darken_reset()`, `darken_entity_delete()`, and the `DARKEN_DELETE` branch inside `darken_update()`.

Returning function pointers as `void *`, and comparing the result against the sentinels, relies on your target having a single flat address space (see [Requirements](#requirements)).

## Delete, migrate, swap

There is no pause/resume in Darken. These three primitives cover deleting an entity, moving it into a *different* `darken_t`, and swapping two entities' positions — including across two different ctx's.

```c
darken_entity_delete(e);

// destroy() runs (if set, and if e was active), then e's slot returns to free
// in its own ctx. No-op if e is already free.

darken_entity_t moved = darken_entity_migrate(memcpy, e, &other_pool);

// Copies min(e's stride, other_pool's stride) bytes of e's whole entity
// (header + payload) into a free slot in other_pool, using the function you
// pass first (memcpy), WITHOUT calling destroy(). If e was active, it becomes free in its original pool; if e
// was already free, its original pool is untouched but other_pool still
// gains a new active entity built from e's (already-recycled) bytes -- see
// Gotchas. Returns the entity as it now lives in other_pool, or 0 if
// other_pool is full or is e's own pool.

darken_entity_swap(a, b);

// a and b trade places: pool slot, owner, and active/free status all swap.
// Works even when a and b belong to different darken_t's. Payload data is
// never touched -- only the bookkeeping (slot/owner/pool entries) moves.
// The entities' memory stays in the storage block it came from -- see Gotchas.
```

`darken_entity_migrate(copy, entity, dst)` is the tool for a "paused set": keep a second, smaller `darken_t` (it can even use a more compact payload struct than the active one — see Gotchas for what a stride mismatch does) that you simply never pass to `darken_update()`, and migrate entities into and out of it as needed.

The first argument is the function that copies the bytes: `memcpy`, or anything with its signature, `void *copy(void *to, const void *from, size_t count)` (the return value is ignored). Pass it by name, like `alloc` in `DARKEN_ALLOC()`: a function-like macro of the same name is not expanded that way, and a `memcpy` with another signature does not fit the parameter. SGDK's `memcpy` returns `void` and takes a `u16` length, so there pass a small wrapper with the standard signature:

```c
static void *copy_bytes(void *to, const void *from, size_t count)
{
    memcpy(to, from, (u16)count);
    return to;
}

darken_entity_migrate(copy_bytes, e, &other_pool);
```

`darken_entity_migrate()` is an ordinary function, so its arguments are evaluated once and any expression is safe to pass, including `_entity` inside a `DARKEN_FOREACH` body. It returns the entity as it now lives in `dst`, or `0` if `dst` is full or is the entity's own ctx.

`darken_entity_swap()` is lower-level still: it never touches `size` or payload data in either ctx, so it's the right tool when you want to trade two entities' positions directly rather than copy anything. Both entities may belong to the same ctx or to different ctx's.

## Iterating

```c
DARKEN_FOREACH(&m,
{
    DARKEN_DATA(struct MyComponent, data, _entity);
    data->hp -= 1;
});
```

Visits active entities in **reverse** slot order (`size-1` down to `0`), which makes deleting the **currently visited** entity safe.

One subtlety: deleting a *different* entity from inside the body whose slot is **lower** than the current one moves the last active entity (already visited) into that not-yet-reached slot, so it is visited a second time in the same pass. Callbacks that advance internal timers will see that entity advance twice. Deleting an entity at a higher slot does not cause this.

More generally, deleting, migrating, or swapping other entities from inside the iteration body can affect which entities are visited during that pass.

The `ctx` argument is evaluated more than once by `DARKEN_FOREACH`, so pass a stable expression such as `&m`, not an expression with side effects.

The loop variable is always named `_entity` (the loop also uses `_index` and `_pool` internally). Two `DARKEN_FOREACH` loops can be nested, but the inner loop's names shadow the outer ones: copy the outer `_entity` into a local before starting the inner loop.

## API reference

| Symbol                                         | What it does                                                                                                         |
| ---------------------------------------------- | -------------------------------------------------------------------------------------------------------------------- |
| `DARKEN_ALLOC(alloc, capacity, payload_size)`  | Heap-backed `darken_t`; `alloc` is `malloc()` or similar                                                             |
| `darken_free(free, ctx)`                       | Frees what `DARKEN_ALLOC` allocated with the `free` function you pass; does not call `destroy()`.                    |
| `DARKEN_DECLARE(name, capacity, payload_size)` | Declares static storage (no `darken_t` yet)                                                                          |
| `DARKEN_BIND(name)`                            | `darken_t` view over `DARKEN_DECLARE`d storage, for runtime (re)binding                                              |
| `DARKEN_INIT(name)`                            | Same, as a braced initializer (declarations only)                                                                    |
| `darken_init(ctx)`                             | Lays entities out over the storage block and resets the logical population to zero.                                  |
| `DARKEN_SPAWN(ctx)`                            | Takes a slot from the free zone; evaluates to the entity, or `0` if full                                             |
| `DARKEN_DATA(type, var, entity)`               | Declares `type *var` pointing at `entity`'s payload                                                                  |
| `DARKEN_ENTITY(data)`                          | Recovers the `darken_entity_t` from a payload pointer                                                                |
| `DARKEN_STATE(fn)`                             | Converts a callback to `darken_state_t` (typed-payload callbacks)                                                    |
| `darken_entity_delete(entity)`                 | Destroys (if active) and frees an entity. Returns 1 if deleted, 0 if it was already free                             |
| `darken_entity_migrate(copy, entity, dst)`     | Copies an entity into another `darken_t` with `copy` (`memcpy`); see above. Returns the moved entity, or `0`         |
| `darken_entity_swap(e1, e2)`                   | Trades two entities' positions, even across two different ctx's. Returns 1 if swapped, 0 if they are the same entity |
| `darken_update(ctx)`                           | Runs one frame over the active zone.                                                                                 |
| `darken_reset(ctx)`                            | Destroys all active entities, then empties the pool.                                                                 |
| `DARKEN_FOREACH(ctx, code)`                    | Manual iteration over the active zone (a statement, so it has no value)                                              |
| `DARKEN_ENTITY_IS_ACTIVE/FREE(entity)`         | Zone membership tests                                                                                                |
| `DARKEN_COUNT_ACTIVE/FREE(ctx)`                | Zone sizes                                                                                                           |

Configuration macros (`DARKEN_INDEX_T`, `DARKEN_TAG_T`, `DARKEN_NO_TAG`, `DARKEN_NO_DESTROY`) are covered in [Configuration](#configuration), not repeated here.

## Gotchas

- `capacity`/`size`/`stride` are `DARKEN_INDEX_T` (`uint16_t` by default, or whatever you set `DARKEN_INDEX_T` to), so a single `darken_t` tops out at that type's max value, and the computed entity stride must also fit in it.

- **`update == NULL` is a hard crash, not a no-op.** There's no NULL check before calling `entity->update` — see [Two guarantees you can rely on](#two-guarantees-you-can-rely-on). Always assign it on every spawn.

- **`DARKEN_ALLOC()`, `darken_free()` and `darken_entity_migrate()` take real functions.** `DARKEN_ALLOC()` expands `(alloc)(size)` and the other two take the function as a plain argument, so a function-like macro of the same name is not expanded: on SGDK `malloc` and `free` are such macros, so pass `MEM_alloc` and `MEM_free`. SGDK's `memcpy` does not have the standard signature either (it returns `void` and takes a `u16` length), so pass a wrapper, as shown above. The function given to `darken_free()` must pair with the allocator given to `DARKEN_ALLOC()`.

- **`DARKEN_SPAWN`/`DARKEN_FOREACH` evaluate their `ctx` argument more than once.** `DARKEN_SPAWN(managers[idx++])` contains multiple unsequenced evaluations of `idx++` in one expression and is undefined behavior in C. `DARKEN_FOREACH(managers[idx++], ...)` evaluates its `ctx` argument twice in separate statements, so it is not the same undefined-behavior case, but `idx` still advances twice. Only ever pass a stable expression such as `&m` or a plain pointer variable to either macro.

- **`darken_entity_migrate()` is not a no-op on a free entity.** If `entity` is already free, its source ctx is left untouched, but `dst` still gains a new active entity built from `entity`'s (already-recycled, meaningless) payload bytes. Calling it by mistake on something you thought was already gone silently spends a slot in `dst`, it does not return early.

- **`darken_entity_migrate()` truncates or leaves stale data on a stride mismatch.** Exactly `min(src->stride, dst->stride)` bytes are copied. Moving into a smaller-stride ctx truncates the tail of the payload; moving into a larger-stride one leaves the payload's tail as whatever was already in that recycled slot. The header fields are copied with the rest of the bytes and then `slot`/`owner` are corrected for `dst`. If you rely on specific payload fields surviving a round trip through a smaller ctx, put those fields first in both payload structs.

- **`darken_entity_swap()` across two ctx's moves the bookkeeping, not the memory.** After a cross-ctx swap, an entity still physically lives in the storage block of the ctx it came from, even though it now sits in the other ctx's `pool[]`. `darken_free()` or a new `darken_init()` on the original ctx would leave the other ctx's pool pointing at freed or re-laid-out memory, and the entity may now be managed by a ctx whose payload stride differs from its own. Swap the entities back before freeing or re-initializing either ctx, and only swap across ctx's whose payload types are compatible.

- **No staleness detection.** Darken hands you raw pointers, not generation-checked handles. If you keep a `darken_entity_t` around after deleting it, and a later spawn reuses that exact slot, your old pointer now silently refers to the *new* occupant — same address, different entity. If you need to detect this, roll your own generation counter in `tag` and check it yourself; Darken has no built-in way to ask "is this still the entity I think it is?".

- **`DARKEN_NO_TAG` and `DARKEN_NO_DESTROY` are semantic changes.** Any code touching `entity->tag` or `entity->destroy` simply fails to compile — that's the intended, compile-time feedback, not a bug to work around.

- Fields aren't auto-initialized on spawn (see above) — an entity with a stale or invalid `update` pointer will crash the moment `darken_update()` reaches it.

- **Payload alignment is a precondition.** The payload type used with `DARKEN_DATA()` must not require stricter alignment than `struct darken_entity_t`. See the alignment caveat under [Configuration](#configuration) if you're using `uint64_t`-sized header fields.

- `darken_init()` resets the logical pool without calling `destroy()`. Do not call it on a live population unless that population is intentionally being discarded.

- `darken_free()` releases storage only; it does not run `destroy()` callbacks. Call `darken_reset()` first when destructor side effects are required.

- `DARKEN_ALLOC()` does not handle allocation failure or partial allocation cleanup. Check its returned pointers before calling `darken_init()`; after a partial failure, `darken_free()` releases whatever was allocated, since `free(NULL)` does nothing.

- Toolchain and integer-type constraints (`<stdint.h>`) are covered in [Requirements](#requirements), not repeated here.