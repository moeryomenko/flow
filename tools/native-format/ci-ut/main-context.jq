# Match the source AND the Ninja object. Keep each CMake entry intact, including
# -o, include order and definitions. Never fall back to a lone public variant.
def queue($source; $object):
  ($root + $source) as $file
  | [ .[] | select(.file == $file)
          | select(.output == $object or .output == ($root + "build/format/" + $object)) ]
  | if length == 1 then .[0]
    else error("\($source): expected one \($object), got \(length)") end;

[ .[] | select(.file | startswith($root))
       | select(.file | startswith($root + "build/") | not) ]
| "benchmarks/queue-protocol/" as $b
| "tests/queue-protocol/" as $t
| "tests/consumer/" as $c
| ($b + "CMakeFiles/flow-queue-bench-") as $bench
| ($t + "CMakeFiles/flow-static-queue") as $static
| [
    queue($b + "bench.cpp"; $bench + "commit.dir/bench.cpp.o"),
    queue($b + "count.cpp"; $bench + "count-commit.dir/count.cpp.o"),
    queue($t + "queue-ut.cpp"; $t + "CMakeFiles/flow-queue-deterministic.dir/queue-ut.cpp.o"),
    queue($t + "static-threaded.cpp"; $static + ".dir/static-threaded.cpp.o"),
    queue($c + "static-queue.cpp"; $static + ".dir/__/consumer/static-queue.cpp.o"),
    queue($c + "static-queue-noalloc.cpp"; $static + "-noalloc.dir/__/consumer/static-queue-noalloc.cpp.o")
  ] as $chosen
| ($chosen | map(.file)) as $files
# Preserve all other candidates for the native driver's ambiguity checks.
| map(select(.file as $file | $files | index($file) == null)) + $chosen
