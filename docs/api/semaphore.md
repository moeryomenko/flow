# Async semaphore

Request the `execution` and `extensions` components, link both imported
targets and include `<flow/execution/extensions.hpp>`. These names live in
`flow::execution` outside the N5050 synopsis.

```cpp
namespace ex = flow::execution;
ex::async_semaphore slots(2);
auto work = ex::then(ex::async_acquire(slots),
                     [](ex::async_semaphore::permit permit) noexcept {
                       // Hold the permit while processing one item.
                       permit.reset();
                     });
auto result = ex::sync_wait(std::move(work));
slots.close();
```

## Capacity and ownership

- `explicit async_semaphore(std::size_t capacity)` creates all tokens.
  Zero throws `std::invalid_argument`. Capacity is fixed. The semaphore
  cannot be copied or moved.
- `try_acquire() noexcept` returns `std::optional<permit>`. An empty result
  means the semaphore is closed or a grant is unavailable. It never jumps
  ahead of a queued waiter. It can block on the internal mutex.
- `async_semaphore::permit` is move-only. Default construction and a move
  from an owner leave an empty handle and an empty source respectively.
  Explicit conversion to `bool` tests ownership. Move assignment installs
  the new grant and returns the previous grant. Self-assignment preserves
  ownership. Destruction and `reset()` return a held grant once. All permit
  operations are nonthrowing. Synchronize concurrent access to one permit.
  Independent permits may be returned concurrently from any thread.

## Acquisition and shutdown

`async_acquire(async_semaphore&) noexcept` returns a borrowing sender.
Connecting stores the receiver and can throw if its construction throws.
Destroying an unstarted operation has no effect. Start once and keep the
operation alive until terminal entry. A receiver may destroy it at entry.
Start registers a nonthrowing stop callback before publishing the waiter.
The default never-stop token, Flow inplace tokens and `std::stop_token`
are supported. A custom token needs nonthrowing construction of the
registration from the actual token and callback, nonthrowing retirement
and synchronization with in-flight callbacks.

A pre-stop consumes no capacity. Otherwise start grants immediately or
links the operation into an intrusive FIFO. Returning a grant transfers it
to the oldest remaining waiter. FIFO governs grant order only. It imposes
no wall-clock fairness or callback order. Cancellation unlinks the waiter.
Grant, cancellation and close select one outcome under the mutex. A late
stop cannot revoke a grant. A stop during registration records intent until
registration returns. The operation unlinks and retires its registration
before calling the receiver outside the lock.

- `set_value(permit)` runs on the starting or returning thread.
- `set_stopped()` runs on the starting, cancelling or closing thread.

No completion scheduler is advertised. The semaphore creates no threads
and allocates no heap storage for acquisition or waiting. Token and receiver
implementations have their own costs. Registration retirement can wait
for another thread.

## Reentrant delivery

The outermost return or close drains queued completions on its calling
thread. If a receiver returns another permit or closes a semaphore while
this drain is active, the nested call selects and detaches waiters immediately.
It appends their callbacks to the same thread's drain, including for a
different semaphore. Delivery resumes after the current receiver returns.
The drain uses links in the detached operations and constant stack space.
No helper thread or heap queue is involved. Immediate starts and direct
stop callbacks still run inline. Arbitrary recursion in user code is outside
this bound.

Keep the operation, semaphore and all receiver borrows alive through actual
terminal entry, even when the nested call already returned. Never wait in a
receiver for a completion queued behind it. A grant already detached for
delivery still succeeds after a stop request or close.

## Closing and destruction

`close() noexcept` permanently prevents grants and drains queued requests
with stopped. Future starts stop. Outstanding permits remain valid.
Concurrent calls can help drain. Close is idempotent and does not join
callbacks. Semaphore methods may run concurrently except destruction.
The owner must keep the semaphore alive through all senders, operations,
permits, stop callbacks and in-flight calls. Destruction neither waits nor
calls receivers. A linked waiter or missing token at destruction, or
destroying an operation still queued or awaiting drain delivery, calls `std::terminate`. Other outstanding
borrows cannot all be detected.
