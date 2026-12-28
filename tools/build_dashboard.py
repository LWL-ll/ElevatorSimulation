"""Generate an offline Chinese results dashboard and publication-ready SVG charts.

Uses only Python standard library. Data come from the C++ executable's CSV files.
"""
import argparse
import csv
import json
import math
from pathlib import Path
from xml.sax.saxutils import escape


def read_csv(path):
    with path.open(encoding="utf-8-sig", newline="") as f:
        return list(csv.DictReader(f))


TEXT_FIELDS = {"experiment", "scenario", "split", "strategy", "traffic"}
LABELS = {"rr": "RR", "nc": "NC", "eta": "ETA", "delay": "Delay-aware ETA"}
COLORS = {"rr": "#718096", "nc": "#0891b2", "eta": "#2563eb", "delay": "#d97706"}
EXP = {
    "E02": "调度算法基准对比", "E03": "客流场景", "E04": "客流强度",
    "E05": "电梯数量", "E06": "建筑楼层", "E07": "电梯容量",
    "E08": "延迟权重标定与验证", "E09": "长时高负载", "E10": "规模和计算性能",
}


def num_sort(text):
    try:
        return (0, float(text.rsplit("_", 1)[-1]))
    except ValueError:
        return (1, text)


def svg_chart(rows, exp, metric, title, ylabel, output):
    selected = [r for r in rows if r["experiment"] == exp and r["split"] == "test"]
    if not selected:
        return
    if exp == "E08":
        keys = sorted({r["alpha"] for r in selected})
        categories = [f"{a:g}" for a in keys]
        series = ["delay"]
        indexed = {(f'{r["alpha"]:g}', "delay"): r for r in selected}
    else:
        categories = sorted({r["scenario"] for r in selected}, key=num_sort)
        series = [k for k in LABELS if any(r["strategy"] == k for r in selected)]
        indexed = {(r["scenario"], r["strategy"]): r for r in selected}
    values = {key: r[metric] for key, r in indexed.items()}
    sd_metric = metric.replace("mean_", "sd_", 1)
    deviations = {key: r[sd_metric] for key, r in indexed.items() if sd_metric in r}
    W, H = 1040, 560
    left, top, right, bottom = 95, 82, 30, 100
    pw, ph = W-left-right, H-top-bottom
    rawmax = max((value+deviations.get(key, 0) for key, value in values.items()), default=1)
    tick = max(1e-6, 10 ** math.floor(math.log10(max(rawmax, 1e-6))))
    scale = math.ceil(rawmax/tick*2)/2*tick or 1
    parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">',
             '<rect width="100%" height="100%" fill="white"/>',
             f'<text x="{W/2}" y="38" text-anchor="middle" font-family="Arial" font-size="24" fill="#172b42">{escape(title)}</text>',
             f'<text x="20" y="{top+ph/2}" font-family="Arial" font-size="13" text-anchor="middle" transform="rotate(-90 20 {top+ph/2})">{escape(ylabel)}</text>']
    if deviations:
        parts.append(f'<text x="{W/2}" y="60" text-anchor="middle" font-family="Arial" font-size="13" fill="#607386">Error bars: mean ± 1 sample SD (lower bound clipped at 0)</text>')
    for i in range(6):
        y = top+ph-i*ph/5
        v = scale*i/5
        parts.append(f'<line x1="{left}" y1="{y:.2f}" x2="{W-right}" y2="{y:.2f}" stroke="#dde6ee"/>')
        parts.append(f'<text x="{left-10}" y="{y+4:.2f}" text-anchor="end" font-family="Arial" font-size="12">{v:.2f}</text>')
    group_width = pw/max(1, len(categories))
    bar_width = min(82, group_width*0.75/max(1, len(series)))
    for n, cat in enumerate(categories):
        cx = left+(n+0.5)*group_width
        for j, s in enumerate(series):
            key = (cat, s)
            value = values.get(key, 0)
            h = ph*value/scale
            x = cx+(j-(len(series)-1)/2)*bar_width-bar_width/2
            y = top+ph-h
            parts.append(f'<rect x="{x+2:.2f}" y="{y:.2f}" width="{bar_width-4:.2f}" height="{h:.2f}" rx="2" fill="{COLORS[s]}"/>')
            if key in deviations:
                sd = deviations[key]
                center = x+bar_width/2
                cap = min(8, bar_width/4)
                upper = top+ph-(value+sd)*ph/scale
                lower = top+ph-max(0, value-sd)*ph/scale
                parts.append(
                    f'<g stroke="#172b42" stroke-width="1.5">'
                    f'<line x1="{center:.2f}" y1="{upper:.2f}" x2="{center:.2f}" y2="{lower:.2f}"/>'
                    f'<line x1="{center-cap:.2f}" y1="{upper:.2f}" x2="{center+cap:.2f}" y2="{upper:.2f}"/>'
                    f'<line x1="{center-cap:.2f}" y1="{lower:.2f}" x2="{center+cap:.2f}" y2="{lower:.2f}"/>'
                    '</g>'
                )
        parts.append(f'<text x="{cx:.2f}" y="{top+ph+25}" text-anchor="middle" font-family="Arial" font-size="13">{escape(cat)}</text>')
    for j, s in enumerate(series):
        x = left+j*215
        parts.append(f'<rect x="{x}" y="{H-34}" width="14" height="12" rx="2" fill="{COLORS[s]}"/><text x="{x+20}" y="{H-23}" font-family="Arial" font-size="13">{LABELS[s]}</text>')
    parts.append('</svg>')
    output.write_text('\n'.join(parts), encoding="utf-8")


def compact_trace(path, floors, capacity, travel):
    frames = {}
    if not path.exists():
        return []
    for r in read_csv(path):
        time = int(r["time"])
        car, floor, next_floor = int(r["car"]), int(r["floor"]), int(r["next_floor"])
        phase, remaining, load = r["phase"], int(r["remaining"]), int(r["load"])
        location = f"time {time}, car {car}"
        if not (1 <= floor <= floors and 1 <= next_floor <= floors):
            raise ValueError(f"Invalid replay floor at {location}; expected 1..{floors}")
        if not 0 <= load <= capacity:
            raise ValueError(f"Invalid replay load at {location}; expected 0..{capacity}")
        if remaining < 0 or (phase == "MOVING" and not 1 <= remaining <= travel):
            raise ValueError(f"Invalid replay remaining time at {location}; travel is {travel} s")
        frame = frames.setdefault(time, [time, int(r["waiting"]), int(r["completed"]), []])
        frame[3].append([car, floor, next_floor, r["direction"], phase, remaining, load])
    return [frames[t] for t in sorted(frames)]


HTML = r'''<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>电梯群控实验工作台</title>
<style>
:root{--bg:#eef2f6;--paper:#fff;--ink:#172b42;--sub:#607386;--edge:#d9e2ec;--primary:#2563eb;--rr:#718096;--nc:#0891b2;--eta:#2563eb;--delay:#d97706}*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:14px/1.5 "Microsoft YaHei","Segoe UI",sans-serif}main{max-width:1240px;margin:auto;padding:26px 24px 48px}h1{margin:0 0 5px;font-size:29px;letter-spacing:-1px}h2{font-size:19px;margin:0}p{margin:0;color:var(--sub)}header{display:flex;justify-content:space-between;align-items:end;margin-bottom:22px;gap:12px}.tag{color:var(--sub);font-size:13px}.section{background:var(--paper);border:1px solid var(--edge);border-radius:14px;margin-bottom:18px;padding:21px;box-shadow:0 4px 15px #233c5210}.heading{display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;gap:8px;margin-bottom:17px}.selectors{display:grid;grid-template-columns:1.2fr 1fr 1fr;gap:12px;margin:12px 0 20px}label{display:block;color:var(--sub);font-size:12px;font-weight:600;margin-bottom:5px}select,input,button{font:inherit;color:var(--ink)}select{width:100%;border:1px solid var(--edge);background:white;border-radius:8px;padding:9px 8px}button{cursor:pointer;border:1px solid var(--edge);border-radius:8px;padding:8px 16px;background:white}button.primary{background:#245bd9;color:white;border-color:#245bd9}button:hover{filter:brightness(.95)}.kpis{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:12px;margin:0 0 18px}.kpi{background:#f6f9fc;border:1px solid var(--edge);border-radius:10px;padding:14px;min-width:0}.kpi small{color:var(--sub)}.kpi strong{display:block;font-size:25px;margin:4px 0;line-height:1.18;font-variant-numeric:tabular-nums}.kpi span{display:block;color:#46617b;font-size:12px;overflow-wrap:anywhere}.chart{display:flex;flex-direction:column;gap:13px;padding:4px 0 17px}.barrow{display:grid;gap:10px;grid-template-columns:155px minmax(80px,1fr) 78px;align-items:center}.bartrack{height:24px;background:#edf2f7;border-radius:5px;overflow:hidden}.bar{height:100%;border-radius:5px;transition:width .25s}.barvalue{text-align:right;font-weight:600;font-variant-numeric:tabular-nums}.tablewrap{overflow:auto;border:1px solid var(--edge);border-radius:9px}table{border-collapse:collapse;width:100%;white-space:nowrap}th,td{padding:10px 11px;text-align:right;border-bottom:1px solid var(--edge);font-variant-numeric:tabular-nums}th{font-size:12px;color:var(--sub);background:#f6f9fc}td:first-child,th:first-child{text-align:left}tr:last-child td{border-bottom:0}.hint{font-size:12px;color:var(--sub);margin-top:11px}.warning{color:#9a4b0a}.simhead{display:flex;gap:15px;align-items:center;flex-wrap:wrap;margin-bottom:10px}.clock{font-size:25px;font-weight:700;color:#2563eb;font-variant-numeric:tabular-nums;margin-right:auto}.controlrow{display:flex;align-items:center;gap:9px;flex-wrap:wrap}.controlrow select{min-width:79px;width:auto}.slider{width:100%;accent-color:#2563eb;margin:12px 0}.simgrid{display:grid;grid-template-columns:74px repeat(var(--cars),minmax(72px,1fr));gap:8px;padding:6px 4px 2px}.floors{position:relative;height:390px;color:#607386;font-size:12px}.floorlabel{position:absolute;right:4px;transform:translateY(50%)}.shaft{height:390px;position:relative;background:repeating-linear-gradient(to top,#f4f7fa 0,#f4f7fa calc(100% / var(--floors) - 1px),#cbd7e4 calc(100% / var(--floors) - 1px),#cbd7e4 calc(100% / var(--floors)));border:1px solid #b8c7d7;border-radius:5px}.car{position:absolute;left:9%;right:9%;background:#2563eb;color:#fff;min-height:20px;display:flex;align-items:center;justify-content:center;gap:4px;border-radius:5px;box-shadow:0 2px 6px #294b8c40;font-size:11px;overflow:hidden;transition:none}.car.door{background:#059669}.carhead{text-align:center;color:#37516a;font-weight:600;font-size:13px}.carinfo{text-align:center;color:var(--sub);font-size:12px;min-height:37px;margin-top:5px}.simstats{display:flex;flex-wrap:wrap;gap:8px 18px;color:var(--sub);font-size:13px}.simstats b{color:var(--ink)}.replay-status{color:#047857;font-weight:600}.replay-status.warning{color:#9a4b0a}footer{color:var(--sub);font-size:12px;margin-top:10px}@media(max-width:730px){main{padding:14px 10px}header{align-items:start;flex-direction:column}.section{padding:14px}.selectors{grid-template-columns:1fr}.kpis{grid-template-columns:1fr 1fr}.barrow{grid-template-columns:108px 1fr 60px;font-size:12px}.simgrid{grid-template-columns:45px repeat(var(--cars),minmax(60px,1fr));gap:4px}h1{font-size:24px}}
</style></head><body><main>
<header><div><h1>电梯群控实验工作台</h1><p>多策略调度 · C++17 仿真实验结果</p></div><div class="tag" id="dataset"></div></header>
<section class="section"><div class="heading"><h2>调度实验分析</h2><p>按实验场景选择指标</p></div>
<div class="selectors"><div><label for="experiment">实验</label><select id="experiment"></select></div><div><label for="scenario">场景</label><select id="scenario"></select></div><div><label for="metric">评价指标</label><select id="metric"></select></div></div>
<div id="kpis" class="kpis"></div><div id="chart" class="chart" aria-live="polite"></div>
<div class="tablewrap"><table><thead><tr><th>策略</th><th>AWT (s)</th><th>标准差 (s)</th><th>P95 (s)</th><th>乘梯时间 (s)</th><th>长候梯率</th><th>时限达成率</th><th>运行层数</th><th>未完成</th></tr></thead><tbody id="rows"></tbody></table></div>
<p class="hint" id="notes"></p></section>
<section class="section" id="replay"><div class="heading"><h2>单次仿真回放</h2><p>读取 C++ 程序实际产生的 trace.csv</p></div>
<div class="simhead"><div class="clock" id="clock">00:00</div><div class="controlrow"><button id="play" class="primary">播放</button><button id="reset">重置</button><label for="speed" style="margin:0">速度</label><select id="speed"><option value="2">2×</option><option value="8" selected>8×</option><option value="24">24×</option></select></div></div>
<input type="range" class="slider" id="time" min="0" max="1" value="0" aria-label="仿真时间">
<div class="simstats"><span>候梯人数 <b id="waiting">0</b></span><span>运输完成 <b id="completed">0</b></span><span id="replayStatus" class="replay-status" role="status" hidden></span></div><div class="simgrid" id="simgrid"></div>
<p class="hint">蓝色：移动或准备；绿色：开门停靠。位置由已完成楼层和剩余运行时间插值显示。回放与批量实验独立。</p></section>
<footer>仿真结果不等同于实际电梯控制系统性能；距离与停靠次数仅为运行成本代理指标。未完成请求必须结合统计结果解释。</footer></main>
<script>
const SUMMARY=__SUMMARY__, TRACE=__TRACE__, EXP=__EXPS__, META=__META__;
const STRATEGIES={rr:'RR · 轮询',nc:'NC · 最近电梯',eta:'ETA · 到达时间',delay:'Delay-aware ETA'};
const PALETTE={rr:'#718096',nc:'#0891b2',eta:'#2563eb',delay:'#d97706'};
const METRICS={mean_awt_s:['平均候梯时间','s',false],mean_p95_wait_s:['P95候梯时间','s',false],mean_max_wait_s:['最大候梯时间','s',false],mean_art_s:['平均乘梯时间','s',false],mean_long_wait_rate:['长候梯率','%',false],mean_peak_waiting:['峰值候梯人数','人',false],mean_completion_rate:['时限完成率','%',true],mean_seat_utilization:['座位利用率','%',true],mean_distance_floors:['运行距离','层',false],mean_stops:['停靠次数','次',false],mean_dispatch_us:['平均决策耗时','μs',false],mean_runtime_ms:['仿真耗时','ms',false],mean_unresolved:['结束时未完成','人',false]};
const SCENARIO_NAMES={baseline:'基准场景',up:'上行高峰',down:'下行高峰',mixed:'混合客流',interfloor:'层间交通',alpha_calibration:'权重标定集',alpha_holdout:'权重测试集',long_high_load:'长时高负载'};
const SCENARIO_ORDER=Object.keys(SCENARIO_NAMES);
function scenarioLabel(key){
 if(Object.hasOwn(SCENARIO_NAMES,key))return SCENARIO_NAMES[key];
 const match=key.match(/^(rate|cars|floors|capacity|scale)_(\d+)$/);if(!match)return key;
 const n=Number(match[2]);
 switch(match[1]){
  case 'rate':return `每分钟 ${n} 人`;
  case 'cars':return `${n} 部电梯`;
  case 'floors':return `${n} 层建筑`;
  case 'capacity':return `容量 ${n} 人`;
  case 'scale':return `规模 ${n}`;
 }
}
function compareScenarios(a,b){const first=SCENARIO_ORDER.indexOf(a),second=SCENARIO_ORDER.indexOf(b);return first>=0&&second>=0?first-second:a.localeCompare(b,'zh-CN',{numeric:true})}
const $=id=>document.getElementById(id), f=(n,d=2)=>Number(n).toFixed(d), percent=n=>f(n*100,1)+'%';
function label(r){return STRATEGIES[r.strategy]+(r.experiment==='E08'?' · α='+r.alpha:'')}
function format(v,key){return METRICS[key][1]==='%'?percent(v):f(v)+' '+METRICS[key][1]}
function fill(select,options){select.replaceChildren(...options.map(([v,t])=>new Option(t,v)))}
fill($('experiment'),Object.keys(EXP).map(k=>[k,k+' · '+EXP[k]]));
fill($('metric'),Object.entries(METRICS).map(([id,m])=>[id,m[0]]));
$('dataset').textContent=`${META.runs} 次实验 · 实际输出数据`;
function loadScenarios(){const exp=$('experiment').value,keys=[...new Set(SUMMARY.filter(r=>r.experiment===exp).map(r=>r.scenario))].sort(compareScenarios);fill($('scenario'),keys.map(k=>[k,scenarioLabel(k)]));render()}
function render(){const exp=$('experiment').value,scenario=$('scenario').value,key=$('metric').value;
 const items=SUMMARY.filter(r=>r.experiment===exp&&r.scenario===scenario).sort((a,b)=>exp==='E08'?a.alpha-b.alpha:Object.keys(STRATEGIES).indexOf(a.strategy)-Object.keys(STRATEGIES).indexOf(b.strategy));
 if(!items.length)return;const values=items.map(r=>r[key]),max=Math.max(.0001,...values),bestValue=METRICS[key][2]?Math.max(...values):Math.min(...values);
 const best=items.filter(r=>r[key]===bestValue),bestTitle=best.length>1?`并列最优（${best.length} 项）`:'当前指标最优观测值';
 $('kpis').innerHTML=`<div class="kpi"><small>${bestTitle}</small><strong>${format(bestValue,key)}</strong><span>${best.map(label).join('、')}</span></div><div class="kpi"><small>平均乘客数</small><strong>${f(items[0].mean_generated,0)}</strong><span>每次仿真</span></div><div class="kpi"><small>重复次数</small><strong>${items[0].repetitions}</strong><span>${items[0].split==='calibration'?'标定随机种子':'测试随机种子'}</span></div><div class="kpi"><small>建筑配置</small><strong>${items[0].floors}层 · ${items[0].cars}梯</strong><span>容量 ${items[0].capacity} 人</span></div>`;
 $('chart').innerHTML=items.map(r=>`<div class="barrow"><span>${label(r)}</span><div class="bartrack"><div class="bar" style="width:${Math.max(0,r[key]/max*100)}%;background:${PALETTE[r.strategy]}"></div></div><span class="barvalue">${format(r[key],key)}</span></div>`).join('');
 $('rows').innerHTML=items.map(r=>`<tr><td><span style="color:${PALETTE[r.strategy]};font-weight:600">${label(r)}</span></td><td>${f(r.mean_awt_s)}</td><td>${f(r.sd_awt_s)}</td><td>${f(r.mean_p95_wait_s,1)}</td><td>${f(r.mean_art_s)}</td><td>${percent(r.mean_long_wait_rate)}</td><td>${percent(r.mean_completion_rate)}</td><td>${f(r.mean_distance_floors,1)}</td><td class="${r.mean_unresolved>0?'warning':''}">${f(r.mean_unresolved,1)}</td></tr>`).join('');
 $('notes').textContent=`每个策略使用相同随机种子对应的乘客序列；AWT 是已登梯乘客的平均等待时间，时限完成率以客流生成期结束为边界。当前表格含 ${items.some(r=>r.mean_unresolved>0)?'未完成请求，请谨慎比较平均等待时间。':'结束前已完成所有请求。'}`;
}
$('experiment').addEventListener('change',loadScenarios);$('scenario').addEventListener('change',render);$('metric').addEventListener('change',render);loadScenarios();
let replayIdx=0,timer=null;const speed=() => Number($('speed').value);let shafts=[];
function setupReplay(){if(!TRACE.length){$('replay').hidden=true;return}const cars=TRACE[0][3].length;const floors=META.floors;const grid=$('simgrid');grid.style.setProperty('--cars',cars);grid.style.setProperty('--floors',floors);const labels=document.createElement('div');labels.className='floors';for(let f=1;f<=floors;f++){const l=document.createElement('span');l.className='floorlabel';l.style.bottom=((f-.5)/floors*100)+'%';l.textContent=f+' F';labels.append(l)}const side=document.createElement('div');side.innerHTML='<div class="carhead">楼层</div>';side.append(labels);grid.append(side);
 for(let k=0;k<cars;k++){let wrap=document.createElement('div');wrap.innerHTML=`<div class="carhead">电梯 ${k+1}</div><div class="shaft"><div class="car" aria-label="电梯 ${k+1}"></div></div><div class="carinfo"></div>`;grid.append(wrap);shafts.push([wrap.querySelector('.car'),wrap.querySelector('.carinfo')])}
 $('time').max=TRACE.length-1;$('play').disabled=TRACE.length<2;drawFrame(0)}
function drawFrame(index,animate=false){
 replayIdx=Math.max(0,Math.min(TRACE.length-1,index));const [t,waiting,completed,list]=TRACE[replayIdx],atEnd=replayIdx===TRACE.length-1;
 $('time').value=replayIdx;$('clock').textContent=String(Math.floor(t/60)).padStart(2,'0')+':'+String(t%60).padStart(2,'0');$('waiting').textContent=waiting;$('completed').textContent=completed;
 const remaining=waiting+list.reduce((count,car)=>count+car[6],0),status=$('replayStatus');
 status.hidden=!atEnd;status.classList.toggle('warning',remaining>0);
 status.textContent=atEnd?(remaining>0?`回放结束 · 已完成运输 ${completed} 人 · 尚有 ${remaining} 人未完成`:`回放结束 · 运输完成 ${completed} 人`):'';
 for(const [id,floor,next,dir,phase,left,load] of list){const [car,info]=shafts[id-1];let loc=floor;if(phase==='MOVING')loc=floor+(next-floor)*(1-left/META.travel);car.style.transition=animate&&!atEnd?`bottom ${Math.round(800/speed())}ms linear`:'none';car.style.height=(100/META.floors*.8)+'%';car.style.bottom=((loc-1+.1)/META.floors*100)+'%';car.classList.toggle('door',phase==='DOOR');car.textContent=`${load}/${META.capacity} 人`;info.textContent=phase==='DOOR'?`${floor}F · 开门`:phase==='MOVING'?`${floor}F → ${next}F · ${dir==='UP'?'上行':'下行'}`:`${floor}F · 待命`}
}
function stop(){if(timer!==null)clearInterval(timer);timer=null;$('play').textContent='播放';if(TRACE.length)drawFrame(replayIdx)}
function play(){if(TRACE.length<2||timer!==null)return;if(replayIdx===TRACE.length-1)drawFrame(0);$('play').textContent='暂停';timer=setInterval(()=>{drawFrame(replayIdx+1,true);if(replayIdx===TRACE.length-1)stop()},1000/speed())}
$('play').addEventListener('click',()=>timer===null?play():stop());$('reset').addEventListener('click',()=>{stop();drawFrame(0)});$('time').addEventListener('input',e=>{const index=Number(e.target.value);stop();drawFrame(index)});$('speed').addEventListener('change',()=>{if(timer!==null){stop();play()}});setupReplay();
</script></body></html>'''


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--results", type=Path, default=Path("results"))
    p.add_argument("--trace", type=Path, default=None)
    p.add_argument("--floors", type=int, default=10)
    p.add_argument("--capacity", type=int, default=8)
    p.add_argument("--travel", type=int, default=3)
    args = p.parse_args()
    if args.floors < 1 or args.capacity < 1 or args.travel < 1:
        p.error("--floors, --capacity and --travel must be positive")
    root = args.results
    rows = [{k: v if k in TEXT_FIELDS else float(v) for k, v in r.items()}
            for r in read_csv(root / "summary.csv")]
    try:
        trace = compact_trace(args.trace or root / "trace.csv", args.floors, args.capacity, args.travel)
    except ValueError as error:
        p.error(str(error))
    runs = len(read_csv(root / "runs.csv"))
    meta = {"runs": runs, "floors": args.floors, "capacity": args.capacity, "travel": args.travel}
    page = HTML.replace("__SUMMARY__", json.dumps(rows, ensure_ascii=False, separators=(",", ":")))
    page = page.replace("__TRACE__", json.dumps(trace, separators=(",", ":")))
    page = page.replace("__EXPS__", json.dumps(EXP, ensure_ascii=False)).replace("__META__", json.dumps(meta))
    (root / "dashboard.html").write_text(page, encoding="utf-8")
    charts = root / "charts"
    charts.mkdir(exist_ok=True)
    for exp, metric, title, unit in [
        ("E02", "mean_awt_s", "E02 - Dispatch policy comparison", "Mean waiting time (s)"),
        ("E03", "mean_awt_s", "E03 - Traffic patterns", "Mean waiting time (s)"),
        ("E04", "mean_awt_s", "E04 - Passenger arrival rates", "Mean waiting time (s)"),
        ("E05", "mean_awt_s", "E05 - Number of elevator cars", "Mean waiting time (s)"),
        ("E06", "mean_awt_s", "E06 - Building height", "Mean waiting time (s)"),
        ("E07", "mean_awt_s", "E07 - Car capacity", "Mean waiting time (s)"),
        ("E08", "mean_awt_s", "E08 - Delay penalty weight (holdout)", "Mean waiting time (s)"),
        ("E09", "mean_p95_wait_s", "E09 - Sustained high demand", "P95 waiting time (s)"),
        ("E10", "mean_runtime_ms", "E10 - End-to-end runtime", "Simulation runtime (ms)"),
    ]:
        svg_chart(rows, exp, metric, title, unit, charts / f"{exp}.svg")
    print(f"Generated dashboard with {runs} trial records, {len(rows)} grouped results, {len(trace)} replay frames.")


if __name__ == "__main__":
    main()
