from pathlib import Path
import tempfile, subprocess as sp,sys,time,json,os,uuid
exe=str(Path(__file__).resolve().parents[1]/'build'/'OrbitCtl.exe')
with tempfile.TemporaryDirectory(dir=Path(__file__).parent) as tmp:
    root=Path(tmp).resolve()
    id=str(uuid.uuid4())
    env=dict(os.environ,LOCALAPPDATA=str(root),CODEX_HOME=str(root),CODEX_THREAD_ID=id)
    (root/'sessions').mkdir()
    (root/'OrbitLimit').mkdir()
    log=root/'sessions'/('rollout-'+id+'.jsonl')
    def tick(n,o):
        with log.open('a') as f:
            print(json.dumps(dict(type='event_msg',payload=dict(type='token_count',info=dict(total_token_usage=dict(total_tokens=n,output_tokens=o,cached_input_tokens=20))))),file=f)
    def week(left,age=0):
        p=root/'OrbitLimit/status.json'
        t=int(time.time())
        p.with_suffix('.tmp').write_text(json.dumps(dict(ok=True,checked_unix=t-age,reset_unix=t+12000,weekly_remaining_pct=left)))
        p.with_suffix('.tmp').replace(p)
    def launch(*args):
        return sp.Popen([exe,*args],cwd=root,env=env,stdout=sp.PIPE,text=True)
    def call(*args,code=0):
        p=launch(*args);s=p.communicate(timeout=10)[0]
        assert p.returncode==code,(args,s,p.returncode)
        return json.loads(s)
    def waitfor(test):
        for _ in range(120):
            if test():return
            time.sleep(.05)
        raise AssertionError('timeout')
    week(35);tick(1000,90)
    assert call('status')['thread_total']==1000
    signal=root/'OrbitLimit'/('guard-'+id+'.json')
    p=launch('watch','--tokens','120','--output','50')
    waitfor(signal.exists)
    assert call('check')['tokens_used']==0
    assert call('watch','--tokens','30',code=2)['error']=='guard_exists'
    tick(1119,139)
    waitfor(lambda:call('check')['tokens_used']==119)
    tick(1120,139)
    assert p.wait(8)==42
    assert call('check',code=42)['reason']=='tokens'
    print('token boundary and concurrent lock OK',flush=True)
    marker=root/'started'
    worker="import time,pathlib;pathlib.Path('started').touch();time.sleep(6);pathlib.Path('should_not_run').touch()"
    p=launch('run','--remaining','15','--',sys.executable,'-c',worker)
    waitfor(marker.exists)
    week(15)
    assert p.wait(7)==42
    assert call('check',code=42)['reason']=='weekly'
    assert call('run','--remaining','15','--',sys.executable,'-c',"open('bad','w')",code=42)['reason']=='weekly'
    assert not (root/'bad').exists()
    week(60,700);assert call('watch','--remaining','5',code=2)['reason']=='weekly_data_unavailable'
    week(60)
    p=launch('watch','--output','1')
    waitfor(lambda:json.loads(signal.read_text())['state']=='watching')
    tick(1121,140)
    assert p.wait(8)==42
    assert call('check',code=42)['reason']=='output'
    assert not (root/'should_not_run').exists()
    p=launch('watch','--output','2')
    waitfor(lambda:json.loads(signal.read_text())['state']=='watching')
    call('cancel')
    assert p.wait(5)==3
    assert call('check',code=3)['state']=='cancelled'
    assert call('run','--remaining','20','--',sys.executable,'-c','pass')['state']=='finished'
    print('weekly, job termination, preflight, stale, output, cancel, normal exit OK')
