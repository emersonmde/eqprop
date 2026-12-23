"""Aggregate results/*.json into results/summary.json and print a table.
Paired comparisons use the same board/temperature/init seeds (run index i)."""
import json, glob, os, statistics as st
os.chdir(os.path.dirname(os.path.abspath(__file__)))
# mc_train.py outputs only (they carry 'summary' and 'runs'; fwsim files have other fields)
R = {os.path.basename(f)[:-5]: d for f in glob.glob('results/*.json')
     for d in [json.load(open(f))] if isinstance(d, dict) and 'runs' in d and 'summary' in d}
base = {r['i']: r for r in R['real_fixed']['runs']}
out = {}
print(f"{'experiment':28s} {'n':>4s} {'ok%':>6s} {'paired_base%':>12s} {'ep_med':>7s} {'ep_p90':>7s} {'conv_med':>9s} {'margin_med_mV':>13s} {'drift_ok%':>9s}")
for name, d in sorted(R.items()):
    runs = d['runs']; n = len(runs)
    ok = [r for r in runs if r['ok']]
    pb = [base[r['i']]['ok'] for r in runs if r['i'] in base]
    eps = sorted(r['epochs'] for r in ok)
    conv = sorted(r['conversions'] for r in ok if r.get('conversions'))
    marg = sorted(r['margin'] for r in ok if r.get('margin') is not None)
    drift = [all(r['drift_ok'].values()) for r in ok if r.get('drift_ok')]
    def med(x): return x[len(x)//2] if x else None
    def p90(x): return x[int(0.9*(len(x)-1))] if x else None
    s = dict(n=n, success=len(ok)/n, paired_base_success=(sum(pb)/len(pb) if pb else None),
             epochs_median=med(eps), epochs_p90=p90(eps), conversions_median=med(conv),
             margin_median_V=med(marg), margin_p10_V=(marg[len(marg)//10] if marg else None),
             drift_all_ok=(sum(drift)/len(drift) if drift else None),
             drift_each={k: sum(r['drift_ok'][k] for r in ok)/len(ok) for k in (ok[0]['drift_ok'] if ok and ok[0].get('drift_ok') else {})})
    out[name] = s
    f = lambda v, m=100: '-' if v is None else f"{v*m:.1f}"
    print(f"{name:28s} {n:4d} {f(s['success']):>6s} {f(s['paired_base_success']):>12s} {str(s['epochs_median']):>7s} {str(s['epochs_p90']):>7s} {str(s['conversions_median']):>9s} {f(s['margin_median_V'],1000):>13s} {f(s['drift_all_ok']):>9s}")
json.dump(out, open('results/summary.json', 'w'), indent=1)
print(json.dumps(out['real_fixed']['drift_each']))
