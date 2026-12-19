import subprocess
r=subprocess.run(["cl","@hot_swap.rsp"],capture_output=True,text=True); print(r.returncode,"\n".join(l for l in r.stdout.split("\n") if "error" in l)[:1500])
