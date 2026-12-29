#!/usr/bin/env python3
"""Fail-closed installed Flow qualification. No source-header fallback."""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

BASE = '3f84ecd0460e8e01f2c964262f6215706f34420f'
LITERAL_SHA256 = '6a1d67085383f635e2c7f940c9caf9f48816e86c7cf4722705a91d0de2a8336c'
ORACLE_CASES = (
    'identity', 'short', 'moves', 'calls33', 'calls36', 'calls67', 'immovable',
    'const_prvalue', 'noexcept_move', 'borrow', 'default_guards', 'call_unwind',
    'argument_unwind',
)
REDUCTIONS = ('move', 'lifetime', 'noexcept')
TOOLCHAINS = (
    ('gcc', 'portable', 23), ('gcc', 'portable', 26), ('gcc', 'strict', 26),
    ('clang', 'portable', 23), ('clang', 'portable', 26), ('clang', 'clang-compat', 26),
)
SANITIZERS = ('none', 'address', 'undefined', 'thread')
LONG_TESTS = (
    'public-long-chain-calls33', 'public-long-chain-calls35', 'public-long-chain-calls36',
    'public-long-chain-calls67', 'public-long-unwind-calls36',
    *(f'public-long-chain-calls{n}' for n in range(254, 259)),
)

def selected_sanitizers(mode):
    return {'address-undefined': {'address', 'undefined'}, 'none': set()}.get(mode, {mode})

def arguments(record):
    return record.get('arguments') or shlex.split(record['command'])

def sanitizer_set(args):
    result = set()
    for arg in args:
        if arg.startswith('-fsanitize='):
            result.update(arg.split('=', 1)[1].split(','))
    return result

def include_paths(args, directory):
    paths = []
    i = 0
    while i < len(args):
        token = args[i]
        if token in ('-I', '-isystem', '-iquote', '-idirafter'):
            i += 1
            if i == len(args):
                raise ValueError('missing include argument')
            value = args[i]
        else:
            value = None
            for flag in ('-isystem', '-iquote', '-idirafter', '-I'):
                if token.startswith(flag) and len(token) > len(flag):
                    value = token[len(flag):]
                    break
        if value is not None:
            p = Path(value)
            paths.append((p if p.is_absolute() else directory / p).resolve())
        i += 1
    return paths

def audit_commands(producer_file, consumer_file, prefix, source, kit, producer, mode, standard, oracles=False):
    producer_records = json.loads(producer_file.read_text())
    consumer_records = json.loads(consumer_file.read_text())
    required_sources = {'public-domains.cpp', 'public-calls35.cpp',
                        *(f'domain-{n}.cpp' for n in range(254, 259))}
    if oracles:
        required_sources = {'probe.cpp', *(f'{name}.cpp' for name in REDUCTIONS)}
    public_records = [r for r in consumer_records if Path(r['file']).name in required_sources]
    if not producer_records or {Path(r['file']).name for r in public_records} != required_sources:
        raise ValueError('empty producer or missing real public consumer compilation')
    if oracles and len(public_records) != 2 * (len(ORACLE_CASES) + len(REDUCTIONS)):
        raise ValueError('incomplete oracle compilation database')
    expected = selected_sanitizers(mode)
    for record in [*producer_records, *public_records]:
        args = arguments(record)
        if sanitizer_set(args) != expected:
            raise ValueError(f'sanitizer mismatch in {record["file"]}')
        if any(a.startswith('-fno-sanitize=') or a.startswith('-fsanitize-recover=') for a in args):
            raise ValueError('sanitizer disabling/recovery flag is not permitted')
        wanted = {'c++23', 'gnu++23', 'c++2b', 'gnu++2b'} if standard == 23 else {'c++26', 'gnu++26', 'c++2c', 'gnu++2c'}
        modes = [a.split('=', 1)[1] for a in args if a.startswith('-std=')]
        if not modes or modes[-1] not in wanted:
            raise ValueError(f'language standard mismatch in {record["file"]}')
    expected_include = (prefix / 'include').resolve()
    forbidden = [(source / 'include').resolve(), (kit / 'include').resolve(), producer.resolve(), (producer.parent / 'consumer/control').resolve(),
                 (kit.parents[2] / 'include').resolve() if len(kit.parents) >= 3 else kit.resolve()]
    for record in public_records:
        paths = include_paths(arguments(record), Path(record['directory']))
        if expected_include not in paths:
            raise ValueError('consumer does not include relocated installed prefix')
        for path in paths:
            if any(path == bad or path.is_relative_to(bad) for bad in forbidden):
                raise ValueError(f'build-tree/header overlay leaked into consumer: {path}')
    return {'producer_translation_units': len(producer_records), 'public_translation_units': len(public_records),
            'sanitizers': sorted(expected), 'installed_include': str(expected_include)}

def audit_oracles(names, consumer):
    required = {'shared-literals-current'}
    for mode in ('literal', 'actual'):
        required.update(f'flow_{mode}_{name}' for name in ORACLE_CASES)
        required.update(f'flow_repro_{mode}_{name}' for name in REDUCTIONS)
    if not required.issubset(names):
        raise ValueError('missing oracle tests: ' + ', '.join(sorted(required - names)))
    literal = consumer / 'generated/oracles/literal.inc'
    if hashlib.sha256(literal.read_bytes()).hexdigest() != LITERAL_SHA256:
        raise ValueError('literal expressions differ from revision 3')

class StageFailure(Exception):
    pass

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--results', type=Path, required=True)
    parser.add_argument('--family', choices=('gcc', 'clang'), required=True)
    parser.add_argument('--compiler', required=True)
    parser.add_argument('--oracles', action='store_true', help='run the portable literal comparisons')
    parser.add_argument('--profile', choices=('portable', 'strict', 'clang-compat'), required=True)
    parser.add_argument('--standard', type=int, choices=(23, 26), required=True)
    parser.add_argument('--sanitizer', choices=(*SANITIZERS, 'address-undefined'), default='none')
    args = parser.parse_args()
    source, build, results = args.source.resolve(), args.build.resolve(), args.results.resolve()
    kit = Path(__file__).resolve().parents[1]
    results.mkdir(parents=True, exist_ok=True)
    metadata = {'baseline': BASE, 'oracles': args.oracles, 'family': args.family, 'profile': args.profile,
                'standard': args.standard, 'sanitizer': args.sanitizer, 'status': 'failed',
                'started_at': datetime.datetime.now(datetime.timezone.utc).isoformat(), 'stages': []}
    environment = dict(os.environ)
    for flag in ('CXXFLAGS', 'CFLAGS', 'CPPFLAGS', 'LDFLAGS', 'CPATH', 'CPLUS_INCLUDE_PATH', 'CMAKE_PREFIX_PATH', 'flow_DIR'):
        environment.pop(flag, None)
    args.compiler = shutil.which(args.compiler) or args.compiler
    environment.update(FLOW_DOMAIN_CXX=args.compiler, FLOW_DOMAIN_PROFILE=args.profile,
                       FLOW_DOMAIN_SANITIZER=args.sanitizer, FLOW_DOMAIN_TRACE_DIR=str(results / 'traces'),
                       ASAN_OPTIONS='detect_leaks=1:halt_on_error=1:abort_on_error=1',
                       LSAN_OPTIONS='exitcode=23:report_objects=1',
                       UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1',
                       TSAN_OPTIONS='halt_on_error=1:exitcode=66')
    current = 'setup'
    def run(stage, command):
        nonlocal current
        current = stage
        metadata['stages'].append({'name': stage, 'command': list(map(str, command)), 'status': 'running'})
        record = metadata['stages'][-1]
        log = results / f'{len(metadata["stages"]):02d}-{stage}.log'
        record['log'] = log.name
        with log.open('w') as stream:
            stream.write('$ ' + shlex.join(list(map(str, command))) + '\n')
            stream.flush()
            try:
                result = subprocess.run(list(map(str, command)), env=environment,
                                        stdout=stream, stderr=subprocess.STDOUT, timeout=1800)
            except subprocess.TimeoutExpired as error:
                record.update(status='timeout')
                stream.write('timeout\n')
                raise StageFailure(f'{stage} timed out') from error
            except OSError as error:
                record.update(status='launch-failed')
                stream.write(str(error) + '\n')
                raise StageFailure(f'{stage} could not launch: {error}') from error
        record.update(exit_code=result.returncode, status='passed' if result.returncode == 0 else 'failed')
        print(log.read_text(), flush=True)
        if result.returncode:
            raise StageFailure(f'{stage} failed with exit {result.returncode}')
        return log.read_text()
    try:
        if args.oracles and args.profile != 'portable':
            raise StageFailure('literal comparisons require portable Flow')
        if (args.family, args.profile, args.standard) not in TOOLCHAINS:
            raise StageFailure('unsupported compiler/profile/standard combination')
        if build.exists():
            raise StageFailure('build directory must not already exist')
        build.mkdir(parents=True)
        cmake = run('cmake-version', ['cmake', '--version'])
        match = re.search(r'cmake version (\d+)\.(\d+)\.(\d+)', cmake)
        if not match or tuple(map(int, match.groups())) < (4, 4, 0):
            raise StageFailure('CMake 4.4+ is required; no version downgrade')
        version = run('compiler-version', [args.compiler, '--version'])
        if ('clang version' in version) != (args.family == 'clang'):
            raise StageFailure('compiler family mismatch')
        run('ninja-version', ['ninja', '--version'])
        head = run('baseline-identity', ['git', '-C', source, 'rev-parse', 'HEAD']).splitlines()[-1].strip()
        if head != BASE:
            raise StageFailure('Flow source is not the pinned baseline worktree')
        current = 'candidate-identity'
        relative = 'include/flow/detail/execution/domains.hpp'
        patch = subprocess.check_output(['git', '-C', source, 'diff', '--no-ext-diff', '--binary', BASE, '--', relative])
        if not patch or (source / relative).read_bytes() != (kit.parents[2] / relative).read_bytes():
            raise StageFailure('candidate does not match the reviewed evaluator')
        (results / 'candidate.patch').write_bytes(patch)
        metadata['patch_sha256'] = hashlib.sha256(patch).hexdigest()
        run('audit-controls', [sys.executable, '-B', kit / 'ci/test_audit.py'])
        toolchain = kit / 'ci/toolchain.cmake'
        common = [f'-DCMAKE_CXX_COMPILER={args.compiler}', f'-DCMAKE_TOOLCHAIN_FILE={toolchain}',
                  f'-DCMAKE_CXX_STANDARD={args.standard}', '-DCMAKE_CXX_STANDARD_REQUIRED=ON',
                  '-DCMAKE_CXX_EXTENSIONS=OFF', '-DCMAKE_BUILD_TYPE=Debug', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON']
        preflight = build / 'preflight'
        run('runtime-configure', ['cmake', '-S', kit / 'ci/preflight', '-B', preflight, '-G', 'Ninja', *common])
        run('runtime-build', ['cmake', '--build', preflight, '--parallel', '2'])
        # Runtime startup failures are failures, never source verdicts or skips.
        run('runtime-preflight', [preflight / 'runtime-smoke'])
        producer = build / 'producer'
        install = build / 'install-prefix'
        run('producer-configure', ['cmake', '-S', source, '-B', producer, '-G', 'Ninja', *common,
                                  '-DFLOW_ENABLE_EXECUTION=ON', f'-DFLOW_EXECUTION_PROFILE={args.profile}',
                                  '-DBUILD_TESTING=OFF', f'-DCMAKE_INSTALL_PREFIX={install}'])
        run('producer-build', ['cmake', '--build', producer, '--parallel', '3'])
        run('producer-install', ['cmake', '--install', producer])
        relocated = build / 'relocated-prefix'
        install.rename(relocated)
        if (relocated / relative).read_bytes() != (source / relative).read_bytes():
            raise StageFailure('installed evaluator differs from the candidate')
        consumer = build / 'consumer'
        project = kit / 'shared-oracles' if args.oracles else kit
        run('consumer-configure', ['cmake', '-S', project, '-B', consumer, '-G', 'Ninja', *common,
                                  f'-DFLOW_EXECUTION_PROFILE={args.profile}', f'-DCMAKE_PREFIX_PATH={relocated}'])
        run('consumer-build', ['cmake', '--build', consumer, '--parallel', '2'])
        run('consumer-rebuild', ['cmake', '--build', consumer, '--parallel', '2'])
        current = 'compile-command-audit'
        audit = audit_commands(producer / 'compile_commands.json', consumer / 'compile_commands.json',
                               relocated, source, kit, producer, args.sanitizer, args.standard, args.oracles)
        (results / 'compile-command-audit.json').write_text(json.dumps(audit, indent=2) + '\n')
        inventory_log = run('test-inventory', ['ctest', '--test-dir', consumer, '--show-only=json-v1'])
        inventory = json.loads(inventory_log.split('\n', 1)[1])
        names = {t['name'] for t in inventory['tests']}
        for test in inventory['tests']:
            if any(p['name'] in ('DISABLED', 'WILL_FAIL') and p['value'] for p in test['properties']):
                raise StageFailure('disabled or inverted test')
        if args.oracles:
            audit_oracles(names, consumer)
        elif not {'public-domain-expression', 'helper-expression', 'literal-capacity',
                'generated-helper-is-current', 'literal-oracle-is-current', *LONG_TESTS}.issubset(names):
            raise StageFailure('required public/long-chain tests are missing')
        run('public-tests', ['ctest', '--test-dir', consumer, '--no-tests=error', '--output-on-failure',
                             '--verbose', '--output-junit', results / 'ctest-junit.xml'])
        if args.oracles:
            metadata['status'] = 'passed'
            return 0
        current = 'trace-audit'
        for case in ('33-normal', '36-normal', '67-normal', '36-unwind'):
            def trace(which):
                path = results / 'traces' / f'calls-{case}-{which}.json'
                return json.loads(path.read_text())
            reference = trace('literal')
            if not reference.get('events') or reference != trace('actual'):
                raise StageFailure(f'trace mismatch for {case}')
        metadata['status'] = 'passed'
        return 0
    except (StageFailure, ValueError, OSError, subprocess.SubprocessError) as error:
        metadata.update(failure_phase=current, error=str(error))
        print(f'Qualification failed at {current}: {error}', file=sys.stderr)
        return 1
    finally:
        metadata['finished_at'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        (results / 'result.json').write_text(json.dumps(metadata, indent=2) + '\n')
        if build.exists():
            for path in build.rglob('CMakeConfigureLog.yaml'):
                target = results / 'build-logs' / path.relative_to(build)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, target)
            for phase in ('producer', 'consumer', 'preflight'):
                for name in ('CMakeCache.txt', 'compile_commands.json'):
                    path = build / phase / name
                    if path.is_file():
                        target = results / 'build-logs' / phase / name
                        target.parent.mkdir(parents=True, exist_ok=True)
                        shutil.copy2(path, target)
            if args.oracles:
                for path in (build / 'consumer').glob('flow_*.json'):
                    shutil.copy2(path, results / path.name)
            temporary = build / 'consumer/Testing/Temporary'
            if temporary.exists():
                shutil.copytree(temporary, results / 'ctest-temporary', dirs_exist_ok=True)

if __name__ == '__main__':
    sys.exit(main())
