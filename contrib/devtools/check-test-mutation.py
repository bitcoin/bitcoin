#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

import csv
from functools import partial
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

sys.path.append(str(Path(__file__).resolve().parents[2] / 'test'))
import subprocess_utils  # type: ignore[import]


def git_output(*args):
    return subprocess.check_output(['git', *args])


def mutation_commits(revision):
    # --no-walk lists a single commit without its ancestors and has no effect on a range
    revs = git_output('log', '--no-walk', '--reverse', '--format=%H %s', '--end-of-options', revision, '--').splitlines()
    subjects = (line.partition(b' ') for line in revs)
    commits = [sha.decode() for sha, _, subject in subjects if subject.startswith(b'test-mutation:')]
    if not commits:
        sys.exit(f'No test-mutation: commits in {revision}')
    return commits


def mutation(commit):
    # Preserve patch bytes, including CRLF in changed lines.
    lines = git_output('show', '-s', '--format=%B', commit).split(b'\n')
    begin, end = b'-BEGIN VERIFY MUTATION-', b'-END VERIFY MUTATION-'
    patch = b''
    if lines.count(begin) == 1 and lines.count(end) == 1:
        patch = b'\n'.join(lines[lines.index(begin) + 1:lines.index(end)]) + b'\n'
    if not patch.strip():
        sys.exit(f'Expected one non-empty -BEGIN VERIFY MUTATION- / -END VERIFY MUTATION- block in {commit}')
    return patch


def check_mutations(repo, patches, scratch):
    source = scratch / 'source'
    build = scratch / 'build'
    source.mkdir()

    # Keep Git settings from the caller's checkout out of the temporary repository.
    env = dict(os.environ, PWD=str(source.resolve()))
    for variable in git_output('rev-parse', '--local-env-vars').decode().splitlines():
        env.pop(variable, None)
    run = partial(subprocess_utils.run, cwd=source, env=env)
    run(['git', 'init', '--quiet'])
    # Only the test commits and their parents are needed.
    run(['git', 'fetch', '--quiet', '--depth=2', '--no-tags', '--', repo, *patches])

    jobs = os.environ.get('CMAKE_BUILD_PARALLEL_LEVEL') or str(os.cpu_count() or 1)

    def mutation_caught(revision, patch):
        run(['git', 'switch', '--quiet', '--discard-changes', '--detach', revision])
        if run(['git', 'apply', '--index', '-'], input=patch, check=False).returncode:
            sys.exit('Invalid mutation: patch does not apply')
        run(['cmake', '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Debug',
             '-DAPPEND_CXXFLAGS=-O3 -g2', '-DAPPEND_CFLAGS=-O3 -g2',
             '-DBUILD_GUI=ON', '-DBUILD_UTIL_CHAINSTATE=ON', '-DWITH_ZMQ=ON'])
        if run(['cmake', '--build', build, '-j', jobs], check=False).returncode:
            sys.exit('Invalid mutation: build failed')

        test_dir = Path(tempfile.mkdtemp(dir=build))
        return unit_failed(test_dir) or functional_failed(test_dir)

    def unit_failed(test_dir):
        results = test_dir / 'ctest.xml'
        outcome = run(['ctest', '--test-dir', build, '--output-on-failure',
                       '-j', jobs, '--output-junit', results, '--stop-on-failure'], check=False)
        statuses = {test.attrib['status'] for test in ET.parse(results).iter('testcase')}
        failed = 'fail' in statuses
        if not statuses or bool(outcome.returncode) != failed:
            sys.exit('CTest failed without recording test failures')
        return failed

    def functional_failed(test_dir):
        results = test_dir / 'functional.csv'
        # After a --failfast failure, let the runner wait for its running tests
        # instead of killing its process group, which includes this verifier.
        outcome = run([sys.executable, build / 'test/functional/test_runner.py',
                       '-j', jobs, '--tmpdirprefix', test_dir,
                       '--resultsfile', results, '--failfast'], check=False,
                      env=dict(env, CI_FAILFAST_TEST_LEAVE_DANGLING='1'))
        with results.open(newline='') as f:
            statuses = {row['status'] for row in csv.DictReader(f) if row['test'] != 'ALL'}
        failed = 'Failed' in statuses
        if not statuses or outcome.returncode != int(failed):
            sys.exit('Functional test runner failed without recording test failures')
        return failed

    for commit, patch in patches.items():
        print(f'Checking mutation in {commit}', flush=True)
        if mutation_caught(f'{commit}^', patch):
            sys.exit('Parent with mutation: tests failed')
        print('Parent with mutation: PASS', flush=True)

        if not mutation_caught(commit, patch):
            sys.exit('Test commit with mutation: expected a test failure')
        print('New test caught the mutation: PASS', flush=True)


def main():
    if len(sys.argv) != 2:
        sys.exit(f'Usage: {sys.argv[0]} <commit-or-range>')
    revision = sys.argv[1]
    repo = os.fsdecode(git_output('rev-parse', '--show-toplevel').rstrip(b'\n'))
    patches = {commit: mutation(commit) for commit in mutation_commits(revision)}

    with tempfile.TemporaryDirectory() as scratch:
        check_mutations(repo, patches, Path(scratch))


if __name__ == '__main__':
    try:
        main()
    except (OSError, subprocess.CalledProcessError) as e:
        sys.exit(str(e))
