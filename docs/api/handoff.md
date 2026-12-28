# Outcome-preserving delivery

For the public execution API include `<flow/execution/extensions.hpp>` and
link `flow::execution` and `flow::extensions`. The exception-enabled hosted
facility implements the strong handoff in
[revision 1.1 §30.2](../../specs/flow.spec.md).

```cpp
auto delivery = flow::execution::deliver_on_preserving(
    std::move(source), target_scheduler);
```

The public function captures the source and scheduler by value. The
underlying native adaptor in `<flow/ext/handoff.hpp>` is
`flow::ext::deliver_on_preserving_t`. Connecting the resulting sender reserves owned packet and cause
storage and connects the target's `schedule` sender before connecting the
source. Allocation and child connection can throw from `connect`; the source
has not started at that point and no completion is delivered. A receiver
copy can also throw. Prepared state unwinds in reverse construction order.

## Storage at connect

Before capturing the receiver, handoff reads its environment allocator.
An explicit `with_memory_resource` overlay wins over the underlying
environment. Sender attributes do not select this storage. An absent query
selects `std::allocator<std::byte>`. Allocation failure propagates without
retrying with another allocator.

One `allocate_shared` call rebinds that allocator for a block containing
the control, packet and ownership metadata. The allocator must support the
payload alignment. The facade and active calls keep the control alive.
When they retire, both children and their scope and resource holds are
destroyed even if a receiver retained the delivery error. The envelope
keeps the allocation alive independently. Destroying the envelope first
destroys its packet contents immediately, even while the facade exists.
Handoff reserves no further library storage at start or terminal
capture. Child operations, allocator code and user callbacks have their own
allocation contracts. A retained packet can outlive the operation and be
destroyed on a different thread. Allocator copies must remain usable until
the corresponding deallocation. A retained resource keeps its owner alive.
For a borrowed allocator keep its backing state alive and synchronize it
across those threads. Payload leases retain their original root charge.
Caller-backed handoff remains unsupported.

The source receives the downstream stop token through its forwarding
environment. Regardless of which channel the source completes on, the
adaptor captures the outcome and starts the connected delivery operation. The
delivery receives a `never_stop_token`; other forwarding environment queries
remain available. Independent target rejection or stop can still prevent
delivery. A successful target schedule forwards the original channel and
the decayed payloads as xvalues on the target resource. The native adaptor can report the target for value when the scheduler
is nothrow copyable. The public extension wrapper makes no completion
scheduler claim. Error and stopped paths include target rejection.

## Strong capture and completion signatures

Every declared source payload must be an owning value that can be constructed
in place from the actual completion argument without throwing. Declared
references, raw pointers and arrays, `std::reference_wrapper`,
`std::initializer_list`, and standard borrowed-range types such as
`std::span` and `std::string_view` are rejected. The checks recurse through
`std::tuple`, `std::pair`, `std::array`, `std::optional`, and `std::variant`.
The adaptor cannot validate ownership hidden inside an arbitrary class or
container; its payload must keep any referenced data valid independently of
the source operation. To hand off a buffer, complete with an owning
`memory::lease` or `io::owned_read_result` by value. Passing a view of that
buffer does not transfer its lease.

The sender's completion signatures are the decayed source signatures and
`set_error_t(delivery_error<Packet, Cause>)`. Target typed errors and target
stop do not appear as direct completions. A target schedule sender must
advertise a zero-argument value completion, with no other value overloads.
Its error payloads must be eligible to become owned decayed values; capture
for these errors is allowed to throw.

## `delivery_error<Packet, Cause>`

The error is move-only, with nonthrowing move construction and assignment.
Moving it transfers ownership without moving its stored payloads or cause.
`source_packet_type` and `delivery_cause_type` name the two variant types:

- `source_outcome()` returns the original outcome. Its variant alternatives
  are `std::tuple<Channel, DecayedPayloads...>`, including
  `std::tuple<StoppedTag>` if the source can stop. Identical
  normalized alternatives share one type. The internal `std::monostate`
  alternative is never returned.
- `cause()` returns a separate variant. A scheduling error is
  `std::tuple<ErrorTag, DecayedError>`, and an independent
  scheduler stop is `std::tuple<StoppedTag>`. If constructing
  the typed cause throws, the variant instead holds a `std::exception_ptr`
  for that exception. The original source packet is untouched in each case.

The tags in these tuples belong to the native packet representation.
Use the envelope aliases and visit the variants without assuming public
CPO type identity. Rebuild all users of the envelope after this layout change.
Flow does not promise ABI compatibility across header revisions.

Both accessors are nonthrowing and require a live, non-moved-from lvalue
envelope. Their `const` overloads give read-only access. The non-`const`
overloads let a consumer move out a payload. References returned by these
accessors remain valid while the corresponding stored object is alive, even
across an envelope move. Destroying or replacing the final owning envelope
destroys both stored variants. Retaining the envelope after the adaptor
operation is destroyed keeps contained leases and their original root
retention charges alive. A failed delivery does not reverse or imply
absence of the source's side effects.

Use the normal sender/receiver lifetime rules: keep a started operation and
its required source and scheduler resources alive until terminal completion.
The terminal receiver may destroy the operation. An owned error can then
outlive both child operations; its contained values retain their own
documented external resource requirements. Sharing or mutating an envelope
from multiple threads requires ordinary C++ synchronization.

When used inside [`with_resource`](cleanup.md), the handoff participates in
use-operation retirement. Release runs after the handoff child operations
and their borrows end. Independently owned values and leases in a retained
delivery error can survive that release. A release error takes precedence
over the handoff outcome under the `with_resource` contract.
When nested in a [scope](scope.md), the handoff keeps the scope associated
until its child operations and terminal callback tails retire, including
when the delivery scheduler rejects the outcome.

The hosted adaptor is unavailable with exceptions disabled or through
`try_prepare_static_connection`, even with a STATIC-capable source and
target. It does not reserve managed queue capacity or participate in
coordinated drain admission.
