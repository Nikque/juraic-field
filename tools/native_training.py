"""Exercise the game, match tool and generator for a native PGO build."""
from pathlib import Path
import argparse
import os
import re
import subprocess


SAME = 'the same by the plain way of the fields'


def agent_seeds(seed):
    # core/rng.h and tools/ai_match.cpp, first pair, player A in seat zero.
    mask = (1 << 64) - 1
    stream = 0x6D61746368
    state = (seed ^ (stream * 0xD1342543DE82EF95 + 0x2545F4914F6CDD1D)) & mask

    def split():
        nonlocal state
        state = (state + 0x9E3779B97F4A7C15) & mask
        z = state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & mask
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & mask
        return z ^ (z >> 31)

    def rotate(v, k):
        return ((v << k) | (v >> (64 - k))) & mask

    split()
    state ^= stream
    s = [split() for _ in range(4)]
    numbers = []
    for _ in range(3):
        numbers.append(rotate(s[1] * 5 & mask, 7) * 9 & mask)
        t = (s[1] << 17) & mask
        s[2] ^= s[0]
        s[3] ^= s[1]
        s[1] ^= s[2]
        s[0] ^= s[3]
        s[2] ^= t
        s[3] = rotate(s[3], 45)
    return numbers[0] % 1000000000, numbers[1], numbers[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('game', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--recheck', action='store_true')
    args = parser.parse_args()
    build, game, target = (p.resolve() for p in (args.build, args.game, args.output))
    if not args.recheck:
        target.mkdir(parents=True)

    def run(exe, *arguments, count=False, boards='plain'):
        env = os.environ.copy()
        if 'LLVM_PROFILE_FILE' in env:
            env['LLVM_PROFILE_FILE'] = env['LLVM_PROFILE_FILE'].replace('{program}', exe.stem)
        # (the check after the training counts the lookups of the tables beside the game; the training does not)
        env.pop('JURAIC_ROUTE_COUNT', None)
        env.pop('JURAIC_BOARDS', None)
        if boards:
            env['JURAIC_BOARDS'] = boards
        if count:
            env['JURAIC_ROUTE_COUNT'] = '1'
        subprocess.run([str(exe), *map(str, arguments)], cwd=target, env=env, check=True)

    # The way the game values a field (ai/build.h, JURAIC_BOARDS): the training goes the plain way, that of most processors,
    # whatever this one has, as what it does not run is compiled for size. The check goes the way this processor takes and,
    # where that is another, the plain way after it: the same buttons by both.
    ways = (('optimized', ''), ('optimized-plain', 'plain')) if args.recheck else (('instrumented', 'plain'),)

    def way_gone(result, boards):
        way = re.search(r'^boards: (\S+)$', result, re.M)
        if not way or boards and way[1] != boards:
            raise ValueError(f'the fields were not valued the way asked for ({boards or "any"}):\n{result}')
        return way[1]

    lookups = [0, 0]

    if not args.recheck:
        config = target / 'generator.ini'
        config.write_text('[Generator]\ntarget_chain=3\ntarget_success_count=1\ninitial_seed=191\n'
                          'color_count=4\nbeam_width=24\nrestarts=500\ncandidates_per_parent=4\nthreads=1\n')
        run(build / 'random_19_chain', config)
    for level in (36, 38, 39):
        for ex in (0, 1):
            directory = target / f'lv{level}-ex{ex}'
            if not args.recheck:
                directory.mkdir()
                ledger = directory.with_suffix('.csv')
                ledger.touch()
                seed = 857100 + 10 * level + ex
                width, depth, queues, fixed = 40, 10, 3, 2
                name = f'lv{level}' + ('ex' if ex and level >= 38 else '')
                flags = ('--ex-a', '--ex-b') if ex else ()
                run(build / 'ai_match', '--record-round', 0, 0, directory, ledger, 'training',
                    '--max-frames', 1600, '--threads', 1, '--seed', seed, '--a', name, '--b', 'lv37', '--own-tsumo',
                    '--tables', Path(__file__).resolve().parents[1],
                    '--set', f'cancel={ex}', '--set', 'colors=4',
                    '--param', f'beamWidth={width}', '--param', f'beamDepth={depth}',
                    '--param', f'beamQueues={queues}', '--param', f'beamFixedQueues={fixed}',
                    '--param', 'thinkBudget=0', '--param', 'searchThreads=1', *flags)
                round_seed, first, second = agent_seeds(seed)
                tape = (directory / 'inputs.jfreplay').read_text()
                if not any(l.startswith(f'ROUND {round_seed} ') for l in tape.splitlines()):
                    raise ValueError('recorded round uses a different seed stream')
                (directory / 'ai-case.txt').write_text(f'{width} {depth} {queues} {fixed} 1\n'
                                                        f'{level} {ex} {first}\n37 {ex} {second}\n')
            for stage, boards in ways:
                receipt = directory / f'{stage}.txt'
                run(game, '--check-ai-round', directory, receipt, count=args.recheck, boards=boards)
                result = receipt.read_text()
                if 'matched every button of both seats' not in result:
                    raise ValueError(result)
                for line in result.splitlines():
                    if line.startswith('route tables: '):
                        hits, misses = line[len('route tables: '):].split(', ')
                        lookups[0] += int(hits.split()[0])
                        lookups[1] += int(misses.split()[0])
                way = way_gone(result, boards)
                print(directory.name, SAME if stage == 'optimized-plain' else result, flush=True)
                if way == 'plain':
                    break
    if os.name == 'nt':
        # The AI that plays the real game from its pictures (the picture Ex and its table among them), each level
        # alone: the same sums before and after the training (play/check_picture_round.h).
        for stage, boards in ways:
            receipt = target / f'pictures-{stage}.txt'
            run(game, '--check-picture-rounds', receipt, count=args.recheck, boards=boards)
            result = receipt.read_text()
            rounds = [l for l in result.splitlines() if ' pictures: ' in l]
            if not rounds:
                raise ValueError(result)
            if args.recheck:
                before = [l for l in (target / 'pictures-instrumented.txt').read_text().splitlines() if ' pictures: ' in l]
                if rounds != before:
                    raise ValueError('the picture rounds differ from the training:\n' + result)
                for line in result.splitlines():
                    if line.startswith('route tables: '):
                        hits, misses = line[len('route tables: '):].split(', ')
                        lookups[0] += int(hits.split()[0])
                        lookups[1] += int(misses.split()[0])
            way = way_gone(result, boards)
            print('pictures', SAME if stage == 'optimized-plain' else result, flush=True)
            if way == 'plain':
                break
    # Lv50: rounds that are the same on every machine (tests/fixtures/lv50-match.txt, made on Windows), and 20 seconds at
    # the speed of a match, which the instrumented game may be too slow for.
    for stage, boards in ways:
        receipt = target / f'lv50-{stage}.txt'
        # (the check of the optimized game: up to three times, as a busy machine may miss an answer in the 20 seconds)
        for left in (2, 1, 0) if args.recheck else (0,):
            try:
                run(game, '--check-lv50-match', receipt, boards=boards)
                break
            except subprocess.CalledProcessError:
                if args.recheck:
                    print(receipt.read_text(encoding='utf-8') if receipt.exists() else 'no report of Lv50', flush=True)
                    if not left:
                        raise
        result = receipt.read_text(encoding='utf-8')
        fixed = [l for l in result.splitlines() if l.startswith('決まった局 ')]
        wanted = Path(__file__).resolve().parent.parent / 'tests/fixtures/lv50-match.txt'
        if not fixed or fixed != wanted.read_text(encoding='utf-8').splitlines():
            raise ValueError('the fixed rounds of Lv50 differ from ' + str(wanted) + ':\n' + result)
        way = way_gone(result, boards)
        print('Lv50', *([SAME] if stage == 'optimized-plain' else []), *result.splitlines()[-2:], flush=True)
        if way == 'plain':
            break
    if not args.recheck:
        # (long readings, as in a match: the fixed rounds read little)
        profile = target / 'lv50-profile.txt'
        run(game, '--check-lv50-profile', profile, 80)
        print(profile.read_text(encoding='utf-8'), flush=True)
    if args.recheck:
        print(f'route tables in all rounds: {lookups[0]} hits, {lookups[1]} misses', flush=True)


if __name__ == '__main__':
    main()
