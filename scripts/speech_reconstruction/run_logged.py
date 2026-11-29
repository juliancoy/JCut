"""Run a check and append dated content fingerprints beside the tested source."""
import argparse, datetime, hashlib, json, os, pathlib, subprocess, time

p = argparse.ArgumentParser()
p.add_argument('--output', type=pathlib.Path, required=True)
p.add_argument('--input', type=pathlib.Path, action='append', default=[])
p.add_argument('command', nargs=argparse.REMAINDER)
a = p.parse_args()
command = a.command[1:] if a.command[:1] == ['--'] else a.command
root = pathlib.Path(__file__).resolve().parent
paths = sorted(root.glob('*.py')) + [root.parents[1]/'speech_reconstruction_main.cpp', root.parents[1]/'build/jcut_speech_restore'] + a.input
fingerprints = {str(x):hashlib.sha256(x.read_bytes()).hexdigest() for x in paths if x.is_file()}
a.output.parent.mkdir(parents=True, exist_ok=True)
if a.output.exists():
    raise SystemExit('Refusing to overwrite run output')
record = dict(date=datetime.datetime.now(datetime.timezone.utc).isoformat(), command=command, cwd=os.getcwd(), fingerprints=fingerprints, output=str(a.output), environment={k:os.environ.get(k) for k in ('OPENBLAS_NUM_THREADS','OMP_NUM_THREADS')})
start=time.monotonic()
with a.output.open('w') as stream:
    result=subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT)
record.update(exit_code=result.returncode, result='passed' if result.returncode==0 else 'failed', elapsed_seconds=time.monotonic()-start)
with (root/'test-runs.jsonl').open('a') as stream:
    stream.write(json.dumps(record)+'\n')
print(json.dumps({k:v for k,v in record.items() if k!='fingerprints'}),flush=True)
raise SystemExit(result.returncode)
