# Specify forwarding boundaries in execution domain transforms

Internal wording draft for review. Target clause `[exec.snd.transform]` in N5050.

## Motivation

N5050 describes `transform_sender` with recursively substituted expressions.
For a two-step transform, the literal expression has the shape
`Outer().transform_sender(tag, Inner().transform_sender(tag, source, env), env)`.
That shape has observable effects. A class prvalue can initialize a by-value
parameter directly even when the class is immovable. The outer postfix
expression is evaluated before its arguments. Temporaries created in the
enclosing full-expression live until it completes, subject to the language
rules for by-value parameters. The exception specification observes that same
expression.
[N5050 transform wording](https://timsong-cpp.github.io/cppwp/n5050/exec.snd.transform)
· [Function calls](https://timsong-cpp.github.io/cppwp/n5050/expr.call)
· [Temporary objects](https://timsong-cpp.github.io/cppwp/n5050/class.temporary)

The tested recursive producer passed an immovable prvalue through 64 stages.
It also returned a borrow across a producer's return full-expression and
destroyed its owner before the consumer could inspect the result. A recursive
forwarding continuation preserved that lifetime, while changing the value
category presented to a by-value customization. The experiments establish
concrete discrepancies and leave open the existence of an unrestricted
implementation of the current wording. On revision `c8c9614`, GCC 16.2.1
and Clang 23.1.7 reproduced these observations with the installed portable
C++23 profile at `-O0` and `-O2` with `-fno-elide-constructors`.

## Proposed change

Keep the public declaration. Replace the expression recursion in
`[exec.snd.transform]` with the following exposition-only function model.
Domain types continue to be selected by the queries in paragraphs 1 and 2.
Determine each query type in an unevaluated operand. Construct the selected
domain only at the step that calls its customization.

For a phase `Tag`, selected input domain type `D`, environment type `Env`,
and deduced input type `X`, define the following expressions in the context
of a function with parameters `X&& x` and `const Env& env`.

1. Let *input* be `static_cast<X&&>(x)`. Let *step* be
   `D().transform_sender(Tag(), input, env)` if well-formed. Otherwise let
   *step* be `default_domain().transform_sender(Tag(), input, env)`.
2. The step reaches a fixed point when
   `remove_cvref_t<decltype((step))>` and
   `remove_cvref_t<decltype((input))>` are the same type.
3. If the step reaches a fixed point in the start phase, let *evaluation*
   be *step*. Otherwise, let *evaluation* be a call
   `transform-step<NextTag, NextDomain>(step, env)` to the exposition-only
   function template defined below, deducing `X` afresh from *step*.
   At a completion fixed point, `NextTag` is `start_t` and `NextDomain` is
   the start domain for `env`. In any other case the phase stays the same.
   A continuing start phase uses the same start domain. A continuing
   completion phase determines the completion domain for the expression
   that denotes *step* after deduction and forwarding into the continuation.

`transform-step<Tag, D>(X&& x, const Env& env)` is a `constexpr` function
whose return type is `decltype((evaluation))`, whose exception specification
is `noexcept(evaluation)`, and whose body returns *evaluation* directly.
Its declaration participates only if the step and any required continuation
are well-formed and the sequence has a fixed point in each phase.
Determine this participation before forming the function's exception
specification. A `void` result cannot supply a required continuation's
first argument. Selection of a well-formed customization for a step is final
for that step. A failure to form the remainder makes the sequence unavailable.

The public call participates if
`transform-step<set_value_t, D>(static_cast<Sndr&&>(sndr), env)`
is well-formed, where `D` is the completion domain for the forwarded
expression. The public call returns that expression directly. Its
exception specification is equivalent to applying `noexcept` to that call.

Suggested accompanying note. Each nonfinal result initializes the next
function template's forwarding reference. A materialized class prvalue
is an xvalue when forwarded. Construction of a later domain follows
evaluation of the preceding customization. Temporaries belonging to an
earlier step's continuation call remain alive during the continuation,
including the transition between phases, as specified by the ordinary
language rules. The rules for by-value parameter destruction still apply.
The lifetime of a referent is not extended by returning a reference.

## Change in observable behavior

| Criterion | Literal model in N5050 | Proposed forwarding model |
| --- | --- | --- |
| DT07 | An immovable class prvalue may initialize a by-value parameter directly. | The forwarded xvalue requires viable initialization. A reference parameter may still accept the object. |
| DT08 | The measured prvalue path has zero moves and the literal expression is nonthrowing. | The measured path performs one move and is potentially throwing. Genuine lvalues and xvalues retain their categories. |
| DT11 | The enclosing full-expression controls temporary destruction. | The continuation preserves the tested borrow into start. Earlier frames unwind after their continuations. By-value parameter destruction follows the language's permitted timing. |
| DT12 | An outer postfix expression can construct its domain before inner calls. | Each step constructs its domain within its own invocation. The measured construction and destruction trace differs. |

This is a proposed semantic change to the draft. It can affect overload
viability, exceptions and other observable side effects. Keep tests for
the public sender constraint, cv-insensitive fixed-point recognition,
exact final result type and reference identity, completion then start,
and absence of retry after a selected customization fails downstream.
The proposal adds no depth ceiling. Its finite-chain condition concerns
expression formation. The draft does not prescribe a concrete cycle
diagnostic or promise a particular substitution result for diagnostics
arising in separately instantiated user code.

## Questions for wording review

- Should the change be applied as a defect resolution or prospectively, given
  the observable differences in well-formedness and exception behavior?
- Is participation in overload resolution the preferred treatment for an
  unavailable continuation, or should the public wording specify a mandate?
- Should the standard instead provide a language or library mechanism that
  preserves nested prvalue, lifetime, and sequencing semantics? That option
  would retain the current literal behavior and requires a separate design.

This document records the wording alternative. Exact literal implementation
of the N5050 model remains a separate engineering task.
