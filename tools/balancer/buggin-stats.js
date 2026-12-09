#!/usr/bin/env node
// buggin-stats.js: run headless sims in parallel and explore the results in the browser.
// usage: node buggin-stats.js [--exe ./build/release/buggin] [--cwd .] [--port 8123] [--load out.json[,more.json]]
// --cwd  is the exe's working directory (it loads ./res/upgrades.json relative to it).
// --load starts with existing output files (headless --output files, or a JSON export from the page).
//
// Pages (hash routes, so back/forward and bookmarks work):
//   #/                 summary + charts, everything clickable
//   #/runs?...         filterable, sortable, paged run list (+ which items are over/under-represented)
//   #/run/<id>[/<n>]   one run: every battle, player left / enemy right, stat comparison, build progression
//   #/battles?...      filterable battle list
//   #/items?g=...      item table, #/item/<group>/<name> per-item breakdown and the runs that used it
//   #/stats, #/stat/<k> stat impact, win % by stat difference, scatter with clickable points
// The raw results stay in this process; the page asks for what it shows, so 100k+ runs stay usable.

const http = require('node:http');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { spawn } = require('node:child_process');

const arg = (name, def) => { const i = process.argv.indexOf(name); return i > 0 && process.argv[i + 1] ? process.argv[i + 1] : def; };
const EXE = path.resolve(arg('--exe', './build/release/buggin'));
const CWD = path.resolve(arg('--cwd', '.'));
const PORT = Number(arg('--port', 8123));
const LOAD = arg('--load', '');
const CPUS = os.availableParallelism ? os.availableParallelism() : os.cpus().length;

const WINS_TO_FINISH = 10; // match headless_run
const TIMEOUT_S = 30;      // match sim_tick
const MAX_POINTS = 10000;  // scatter points per stat
const GROUPS = ['upgrades', 'weapons', 'bug'];

// ---------------------------------------------------------------- helpers

const fin = Number.isFinite;
const numOr = v => typeof v === 'number' && fin(v) ? v : null;
const score = d => d > 0 ? 1 : d < 0 ? 0 : 0.5;          // tie (or nan) = half a win
const res3 = d => d > 0 ? 'W' : d < 0 ? 'L' : 'T';
const rate = (s, n) => n ? 100 * s / n : null;
const ci95 = (s, n) => { if (!n) return null; const p = s / n; return 196 * Math.sqrt(p * (1 - p) / n); };
const splitTok = t => { const k = t.indexOf(':'); return [t.slice(0, k), t.slice(k + 1)]; };
const weaponName = w => typeof w === 'string' ? w : w && w.type != null ? String(w.type) : JSON.stringify(w);
const countOf = (list, x) => { let c = 0; for (const v of list) if (v === x) c++; return c; };
const bump = (map, key, sc) => { let a = map.get(key); if (!a) map.set(key, a = { n: 0, s: 0 }); a.n++; a.s += sc; };

function itemKeys(side, group) {
    if (!side) return [];
    if (group === 'bug') return side.bug == null ? [] : [String(side.bug)];
    if (group === 'weapons') return (side.weapons || []).map(weaponName);
    return (side.upgrades || []).map(String);
}
function sideTokens(side) {
    const out = [];
    for (const g of GROUPS) for (const n of itemKeys(side, g)) out.push(g + ':' + n);
    return out;
}
function statOf(side, k) {
    const s = side && side.stats;
    return s ? numOr(s[k]) : null;
}
function statDiff(b, k) {
    const p = statOf(b.player, k), e = statOf(b.enemy, k);
    return p === null || e === null ? null : p - e;
}
function pearson(xs, ys, m) {
    if (m < 2) return null;
    let mx = 0, my = 0;
    for (let i = 0; i < m; i++) { mx += xs[i]; my += ys[i]; }
    mx /= m; my /= m;
    let sxy = 0, sxx = 0, syy = 0;
    for (let i = 0; i < m; i++) { const dx = xs[i] - mx, dy = ys[i] - my; sxy += dx * dy; sxx += dx * dx; syy += dy * dy; }
    return sxx && syy ? sxy / Math.sqrt(sxx * syy) : null;
}
function numParam(q, k) {
    const v = q.get(k);
    if (v === null || v.trim() === '') return null;
    const x = Number(v);
    return fin(x) ? x : null;
}
function rangesOf(q, fields) {
    const out = [];
    for (const f of fields) {
        const lo = numParam(q, 'min_' + f), hi = numParam(q, 'max_' + f);
        if (lo !== null || hi !== null) out.push([f, lo, hi]);
    }
    return out;
}
function inRanges(row, ranges) {
    for (const [f, lo, hi] of ranges) {
        const v = row[f];
        if (v == null || (lo !== null && v < lo) || (hi !== null && v > hi)) return false;
    }
    return true;
}
// nulls always last, stable otherwise
function sortRows(rows, key, dir, allowed) {
    if (!allowed.includes(key)) key = allowed[0];
    const m = dir === 'desc' ? -1 : 1;
    rows.sort((a, b) => {
        const x = a[key], y = b[key];
        const xn = x == null || Number.isNaN(x), yn = y == null || Number.isNaN(y);
        if (xn || yn) return xn - yn;
        return x < y ? -m : x > y ? m : 0;
    });
}
function pageOf(q) {
    const offset = Math.max(0, Math.floor(numParam(q, 'offset') ?? 0));
    const limit = Math.min(1000, Math.max(1, Math.floor(numParam(q, 'limit') ?? 100)));
    return { offset, limit };
}
function csv(rows, cols) {
    const cell = v => {
        const s = v == null ? '' : Array.isArray(v) ? v.join(';') : String(v);
        return /[",\n]/.test(s) ? '"' + s.replace(/"/g, '""') + '"' : s;
    };
    return [cols.join(','), ...rows.map(r => cols.map(c => cell(r[c])).join(','))].join('\n') + '\n';
}

// ---------------------------------------------------------------- jobs
// shell-style quoting so the printed command can be copy-pasted
const quote = a => /^[\w@%+=:,./-]+$/.test(a) ? a : "'" + a.replace(/'/g, "'\\''") + "'";
let job = { state: 'idle', errors: [], commands: [], children: [] };
let data = null;      // last successful result set; stays browsable while a new job runs
let baseline = null;  // compact summary of an earlier result set, for the deltas
let gen = 0;

function startJob(p) {
    const runs = Math.floor(Number(p.runs));
    const procs = Math.floor(Number(p.processes));
    const seed = Math.floor(Number(p.seed));
    if (!(runs >= 1)) throw new Error('runs must be >= 1');
    if (!(procs >= 1)) throw new Error('processes must be >= 1');
    if (!(seed >= 0)) throw new Error('seed must be >= 0');

    const processes = Math.min(procs, runs);
    const extra = String(p.extra || '');
    const extraArgs = extra.split(/\s+/).filter(Boolean);
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'buggin-'));

    const j = {
        state: 'running', total: processes, finished: 0, errors: [], children: [], commands: [],
        started: Date.now(), ended: 0, dir, params: { runs, processes, seed, extra },
    };
    job = j;
    const outputs = [];

    for (let i = 0; i < processes; i++) {
        const n = Math.floor(runs / processes) + (i < runs % processes ? 1 : 0);
        const s = (seed + i) >>> 0;
        const out = path.join(dir, `out_${i}.json`);
        const args = ['--headless', '--n_runs', String(n), '--seed', String(s), '--output', out, ...extraArgs];
        const cmd = [EXE, ...args].map(quote).join(' ');
        j.commands.push(cmd);
        console.log(cmd);
        const child = spawn(EXE, args, { cwd: CWD, stdio: ['ignore', 'ignore', 'pipe'] });
        let stderr = '';
        child.stderr.on('data', d => { stderr = (stderr + d).slice(-2000); });

        let finished = false;
        const finish = (code, signal, err) => {
            if (finished) return;
            finished = true;
            if (code === 0) outputs.push({ seed: s, file: out, cmd });
            else if (j.state !== 'cancelled') j.errors.push({ seed: s, code, signal, stderr: (err ? String(err) + '\n' : '') + stderr });
            if (++j.finished === j.total) finishJob(j, outputs);
        };
        child.on('error', err => finish(null, null, err));
        child.on('close', (code, signal) => finish(code, signal));
        j.children.push(child);
    }
}

function finishJob(j, outputs) {
    j.ended = Date.now();
    if (j.state !== 'cancelled') {
        try {
            outputs.sort((a, b) => a.seed - b.seed);
            const runs = [], procs = [];
            for (const o of outputs) {
                const got = readOutput(o.file).runs;
                procs.push({ seed: o.seed, cmd: o.cmd, first: runs.length, count: got.length });
                for (const run of got) runs.push(run);
            }
            if (!runs.length) throw new Error('no runs in output');
            setData(runs, procs, { params: j.params, elapsed: (j.ended - j.started) / 1000 });
            j.state = 'done';
        } catch (err) {
            j.state = 'error';
            j.errors.push({ stderr: 'Failed to read output: ' + err.message });
        }
    }
    fs.rmSync(j.dir, { recursive: true, force: true });
}

function cancelJob() {
    if (job.state !== 'running') return;
    job.state = 'cancelled';
    for (const c of job.children) c.kill();
}

function readOutput(file) {
    // printf writes nan/inf, which isn't valid JSON
    const text = fs.readFileSync(file, 'utf8').replace(/([:[,]\s*)-?(?:nan|inf(?:inity)?)(?=\s*[,}\]])/gi, '$1null');
    const json = JSON.parse(text);
    if (!json || !Array.isArray(json.runs)) throw new Error(file + ': no "runs" array');
    return json;
}

function loadFiles(list) {
    const runs = [], procs = [];
    for (const f of list) {
        const json = readOutput(f), base = runs.length;
        if (Array.isArray(json.procs) && json.procs.length) {
            for (const p of json.procs) procs.push({ seed: p.seed ?? null, cmd: p.cmd || '', first: base + (p.first || 0), count: p.count });
        } else {
            procs.push({ seed: null, cmd: '', first: base, count: json.runs.length });
        }
        for (const run of json.runs) runs.push(run);
    }
    if (!runs.length) throw new Error('no runs in ' + list.join(', '));
    setData(runs, procs, { source: 'loaded ' + list.map(f => path.basename(f)).join(', ') });
}

function status() {
    const j = job;
    return {
        state: j.state, finished: j.finished, total: j.total, errors: j.errors, params: j.params, commands: j.commands,
        elapsed: j.started ? ((j.ended || Date.now()) - j.started) / 1000 : 0,
        exe: EXE, cwd: CWD, cpus: CPUS,
        gen: data ? data.gen : 0,
        data: data ? { runs: data.R.length, battles: data.nb } : null,
    };
}

// ---------------------------------------------------------------- data model

function setData(runs, procs, meta) {
    if (data && !(baseline && baseline.pinned)) baseline = compact(data);
    const d = buildData(runs, procs, meta);
    d.gen = ++gen;
    data = d;
}

function buildData(runs, procs, meta) {
    let nb = 0;
    for (const run of runs) nb += run.length;
    const R = new Array(runs.length), tokens = new Array(runs.length), runCount = new Map();
    let p = 0;
    for (let r = 0; r < runs.length; r++) {
        while (p < procs.length - 1 && r >= procs[p].first + procs[p].count) p++;
        const run = runs[r], set = new Set(), hps = [];
        let wins = 0, losses = 0, ties = 0, hp = 0, hpN = 0, len = 0, lenN = 0, timeouts = 0, firstLoss = null, seq = '';
        for (let i = 0; i < run.length; i++) {
            const b = run[i], c = res3(b.hp_diff), h = numOr(b.hp_diff), l = numOr(b.length_seconds);
            seq += c;
            hps.push(h);
            if (c === 'W') wins++;
            else if (c === 'L') { losses++; if (firstLoss === null) firstLoss = i + 1; }
            else ties++;
            if (h !== null) { hp += h; hpN++; }
            if (l !== null) { len += l; lenN++; if (l >= TIMEOUT_S) timeouts++; }
            for (const t of sideTokens(b.player)) set.add(t);
        }
        for (const t of set) runCount.set(t, (runCount.get(t) || 0) + 1);
        const last = run.length ? run[run.length - 1].player || {} : {};
        const pr = procs[p] || { seed: null, first: 0 };
        R[r] = {
            id: r, p, seed: pr.seed, local: r - pr.first, n: run.length, wins, losses, ties, won: wins >= WINS_TO_FINISH,
            hp: hpN ? hp : null, hpN, avgHp: hpN ? hp / hpN : null, len: lenN ? len : null, avgLen: lenN ? len / lenN : null,
            timeouts, firstLoss, seq, hps,
            bug: last.bug == null ? null : String(last.bug), weapons: itemKeys(last, 'weapons'), upgrades: itemKeys(last, 'upgrades'),
            nUp: (last.upgrades || []).length,
        };
        tokens[r] = set;
    }
    const d = { runs, procs, R, tokens, runCount, nb, meta, created: Date.now() };
    const keys = new Set();
    for (const run of runs) for (const b of run) for (const s of [b.player, b.enemy]) if (s && s.stats) for (const k in s.stats) keys.add(k);
    d.statKeys = [...keys];
    d.overview = analyze(d);
    return d;
}

function describe(d) {
    const p = d.meta.params, when = new Date(d.created).toLocaleTimeString();
    if (p) return `${d.R.length} runs, ${p.processes} processes, base seed ${p.seed}${p.extra ? ', extra args "' + p.extra + '"' : ''} (finished ${when})`;
    return `${d.meta.source}, ${d.R.length} runs`;
}

function compact(d) {
    const items = {}, summary = {};
    for (const g of GROUPS) for (const it of d.overview.items[g]) items[it.token] = { win: it.win, pWin: it.pWin, runWon: it.runWon };
    for (const s of d.overview.summary) if (s.value !== null) summary[s.label] = s.value;
    return { gen: d.gen, label: describe(d), summary, items, pinned: false };
}

// ---------------------------------------------------------------- analysis

function analyze(d) {
    const { runs, R } = d, n = d.nb;
    let wins = 0, ties = 0, lenSum = 0, lenN = 0, timeouts = 0;
    const reached = [], winsAt = [], hpAt = [], hpAtN = [], lengthHist = new Array(TIMEOUT_S + 1).fill(0);
    const acc = new Map();

    const itemAcc = (side, diff, who) => {
        if (!side) return;
        const sc = score(diff);
        for (const g of GROUPS) {
            const copies = new Map();
            for (const k of itemKeys(side, g)) copies.set(k, (copies.get(k) || 0) + 1);
            for (const [k, c] of copies) {
                const t = g + ':' + k;
                let a = acc.get(t);
                if (!a) acc.set(t, a = { g, name: k, n: 0, score: 0, hp: 0, hpN: 0, copies: 0, pn: 0, ps: 0, en: 0, es: 0 });
                a.n++; a.score += sc; a.copies += c;
                if (fin(diff)) { a.hp += diff; a.hpN++; }
                if (who === 'p') { a.pn++; a.ps += sc; } else { a.en++; a.es += sc; }
            }
        }
    };

    for (const run of runs) {
        for (let i = 0; i < run.length; i++) {
            const b = run[i], h = numOr(b.hp_diff), dlt = h ?? NaN, c = res3(dlt);
            if (c === 'W') wins++; else if (c === 'T') ties++;
            reached[i] = (reached[i] || 0) + 1;
            winsAt[i] = (winsAt[i] || 0) + (c === 'W' ? 1 : 0);
            if (h !== null) { hpAt[i] = (hpAt[i] || 0) + h; hpAtN[i] = (hpAtN[i] || 0) + 1; }
            const l = numOr(b.length_seconds);
            if (l !== null) {
                lenSum += l; lenN++;
                if (l >= TIMEOUT_S) timeouts++;
                lengthHist[Math.max(0, Math.min(Math.floor(l), TIMEOUT_S))]++;
            }
            itemAcc(b.player, dlt, 'p');
            itemAcc(b.enemy, -dlt, 'e');
        }
    }

    // each battle counts once per side owning the item; tie = half a win, so 50% is neutral
    const runWon = new Map();
    for (const s of R) if (s.won) for (const t of d.tokens[s.id]) runWon.set(t, (runWon.get(t) || 0) + 1);
    const items = { upgrades: [], weapons: [], bug: [] };
    for (const [t, a] of acc) {
        const rc = d.runCount.get(t) || 0;
        items[a.g].push({
            token: t, name: a.name, n: a.n, win: rate(a.score, a.n), ci: ci95(a.score, a.n),
            pWin: rate(a.ps, a.pn), pN: a.pn, eWin: rate(a.es, a.en), eN: a.en,
            hp: a.hpN ? a.hp / a.hpN : null, copies: a.copies / a.n,
            runs: rc, runsPct: rate(rc, R.length), runWon: rate(runWon.get(t) || 0, rc),
        });
    }
    const names = {};
    for (const g of GROUPS) names[g] = items[g].map(r => r.name).sort((a, b) => a.localeCompare(b));

    const winsHist = new Array(WINS_TO_FINISH + 1).fill(0);
    let won = 0, winsSum = 0;
    for (const s of R) { winsHist[Math.min(s.wins, WINS_TO_FINISH)]++; if (s.won) won++; winsSum += s.wins; }

    const stats = [];
    const xs = new Float64Array(n), ys = new Float64Array(n);
    for (const k of d.statKeys) {
        let m = 0, aW = 0, aN = 0, bW = 0, bN = 0;
        for (const run of runs) for (const b of run) {
            const x = statDiff(b, k), y = numOr(b.hp_diff);
            if (x === null || y === null) continue;
            xs[m] = x; ys[m] = y; m++;
            if (x > 0) { aN++; if (y > 0) aW++; } else if (x < 0) { bN++; if (y > 0) bW++; }
        }
        stats.push({ stat: k, r: pearson(xs, ys, m), ahead: rate(aW, aN), aheadN: aN, behind: rate(bW, bN), behindN: bN, n: m });
    }

    const seeds = d.procs.map(p => p.seed).filter(s => s != null);
    const S = (label, value, text, href, unit) => ({ label, value: fin(value) ? value : null, text, href: href || null, unit: unit || '' });
    const pctOf = (a, b) => b ? 100 * a / b : null;
    const pt = v => fin(v) ? v.toFixed(1) + '%' : '–';
    const avgLen = lenN ? lenSum / lenN : null;
    const summary = [];
    if (seeds.length) summary.push(S('Seeds', null, seeds.length > 1 ? `${seeds[0]} – ${seeds[seeds.length - 1]}` : String(seeds[0])));
    if (d.meta.elapsed) summary.push(S('Time', null, `${d.meta.elapsed.toFixed(1)} s (${(R.length / d.meta.elapsed).toFixed(0)} runs/s)`));
    summary.push(
        S('Runs', R.length, String(R.length), '#/runs'),
        S('Battles', n, String(n), '#/battles'),
        S('Player win % (per battle)', pctOf(wins, n), pt(pctOf(wins, n)), '#/battles?result=W', '%'),
        S('Ties', pctOf(ties, n), pt(pctOf(ties, n)), '#/battles?result=T', '%'),
        S('Avg battles per run', n / R.length, (n / R.length).toFixed(2), '#/runs?sort=n&dir=desc'),
        S('Avg wins per run', winsSum / R.length, (winsSum / R.length).toFixed(2), '#/runs?sort=wins&dir=desc'),
        S(`Runs with ${WINS_TO_FINISH} wins`, pctOf(won, R.length), pt(pctOf(won, R.length)), '#/runs?outcome=won', '%'),
        S('Avg battle length', avgLen, fin(avgLen) ? avgLen.toFixed(2) + ' s' : '–', '#/battles?sort=len&dir=desc', 's'),
        S(`Timeouts (≥ ${TIMEOUT_S} s)`, pctOf(timeouts, n), pt(pctOf(timeouts, n)), '#/battles?timeout=1', '%'),
    );

    return {
        summary, items, names, stats, statKeys: d.statKeys, winsHist, lengthHist,
        index: { reached, winPct: reached.map((r, i) => rate(winsAt[i], r)), avgHp: reached.map((_, i) => hpAtN[i] ? hpAt[i] / hpAtN[i] : null) },
    };
}

// ---------------------------------------------------------------- queries

const RUN_SORT = ['id', 'wins', 'losses', 'ties', 'n', 'avgHp', 'hp', 'avgLen', 'len', 'nUp', 'timeouts', 'firstLoss', 'seed'];
const RUN_RANGE = ['wins', 'losses', 'ties', 'n', 'nUp', 'avgHp', 'avgLen', 'timeouts', 'firstLoss'];
const RUN_CSV = ['id', 'seed', 'local', 'wins', 'losses', 'ties', 'won', 'n', 'avgHp', 'avgLen', 'timeouts', 'firstLoss', 'seq', 'bug', 'weapons', 'upgrades'];

function filterRuns(d, q) {
    const outcome = q.get('outcome') || '';
    const has = q.getAll('has').filter(Boolean), not = q.getAll('not').filter(Boolean);
    const ranges = rangesOf(q, RUN_RANGE);
    const seed = numParam(q, 'seed');
    const out = [];
    for (const s of d.R) {
        if (outcome === 'won' && !s.won) continue;
        if (outcome === 'lost' && s.won) continue;
        if (seed !== null && s.seed !== seed) continue;
        if (ranges.length && !inRanges(s, ranges)) continue;
        if (has.length || not.length) {
            const t = d.tokens[s.id];
            if (has.some(x => !t.has(x)) || not.some(x => t.has(x))) continue;
        }
        out.push(s);
    }
    sortRows(out, q.get('sort') || 'id', q.get('dir') || 'asc', RUN_SORT);
    return out;
}

function apiRuns(d, q, res) {
    const rows = filterRuns(d, q);
    const fmt = q.get('format');
    if (fmt === 'csv') return download(res, 'buggin-runs.csv', 'text/csv', csv(rows, RUN_CSV));
    if (fmt === 'json') return sendRaw(res, d, rows.map(s => s.id));
    const { offset, limit } = pageOf(q);
    let won = 0, wins = 0, nb = 0, hp = 0, hpN = 0;
    for (const s of rows) { won += s.won ? 1 : 0; wins += s.wins; nb += s.n; if (s.hp !== null) { hp += s.hp; hpN += s.hpN; } }
    const N = rows.length;

    // which player items are over/under-represented in this selection
    let lift = null;
    if (N && N < d.R.length) {
        const cnt = new Map();
        for (const s of rows) for (const t of d.tokens[s.id]) cnt.set(t, (cnt.get(t) || 0) + 1);
        lift = [];
        for (const [t, all] of d.runCount) {
            const c = cnt.get(t) || 0, share = c / N, base = all / d.R.length;
            const [g, name] = splitTok(t);
            lift.push({ token: t, g, name, n: c, all, expected: base * N, share: 100 * share, base: 100 * base, lift: share / base });
        }
    }
    send(res, 200, {
        gen: d.gen, total: N, all: d.R.length, offset, limit, rows: rows.slice(offset, offset + limit),
        agg: { won: rate(won, N), wins: N ? wins / N : null, battles: N ? nb / N : null, hp: hpN ? hp / hpN : null },
        lift,
    });
}

const BATTLE_SORT = ['r', 'no', 'hp', 'len', 'sd'];
const BATTLE_RANGE = ['no', 'hp', 'len', 'sd'];
const BATTLE_CSV = ['r', 'no', 'res', 'hp', 'len', 'pBug', 'eBug', 'pWeapons', 'eWeapons', 'pUp', 'eUp', 'sd'];

function battleTokens(b, side) {
    if (side === 'enemy') return new Set(sideTokens(b.enemy));
    if (side === 'any') return new Set([...sideTokens(b.player), ...sideTokens(b.enemy)]);
    return new Set(sideTokens(b.player));
}

function filterBattles(d, q) {
    const result = q.get('result') || '';
    const side = q.get('side') || 'player';
    const has = q.getAll('has').filter(Boolean), not = q.getAll('not').filter(Boolean), ehas = q.getAll('ehas').filter(Boolean);
    const run = numParam(q, 'run');
    const timeout = q.get('timeout') === '1';
    const stat = d.statKeys.includes(q.get('stat')) ? q.get('stat') : '';
    const ranges = rangesOf(q, stat ? BATTLE_RANGE : BATTLE_RANGE.filter(f => f !== 'sd'));
    const r0 = run !== null ? Math.max(0, Math.floor(run)) : 0;
    const r1 = run !== null ? Math.min(r0 + 1, d.runs.length) : d.runs.length;
    const out = [];
    for (let r = r0; r < r1; r++) {
        const run = d.runs[r];
        for (let i = 0; i < run.length; i++) {
            const b = run[i], c = res3(b.hp_diff);
            if (result && c !== result) continue;
            const len = numOr(b.length_seconds);
            if (timeout && !(len !== null && len >= TIMEOUT_S)) continue;
            const row = { r, no: i + 1, res: c, hp: numOr(b.hp_diff), len };
            if (stat) row.sd = statDiff(b, stat);
            if (ranges.length && !inRanges(row, ranges)) continue;
            if (has.length || not.length) {
                const t = battleTokens(b, side);
                if (has.some(x => !t.has(x)) || not.some(x => t.has(x))) continue;
            }
            if (ehas.length) {
                const t = battleTokens(b, 'enemy');
                if (ehas.some(x => !t.has(x))) continue;
            }
            out.push(row);
        }
    }
    sortRows(out, q.get('sort') || 'r', q.get('dir') || 'asc', BATTLE_SORT);
    return out;
}

function decorate(d, row) {
    const b = d.runs[row.r][row.no - 1], p = b.player || {}, e = b.enemy || {};
    row.pBug = p.bug == null ? null : String(p.bug);
    row.eBug = e.bug == null ? null : String(e.bug);
    row.pWeapons = itemKeys(p, 'weapons');
    row.eWeapons = itemKeys(e, 'weapons');
    row.pUp = (p.upgrades || []).length;
    row.eUp = (e.upgrades || []).length;
    return row;
}

function apiBattles(d, q, res) {
    const rows = filterBattles(d, q);
    if (q.get('format') === 'csv') return download(res, 'buggin-battles.csv', 'text/csv', csv(rows.map(r => decorate(d, r)), BATTLE_CSV));
    const { offset, limit } = pageOf(q);
    let w = 0, hp = 0, hpN = 0, len = 0, lenN = 0;
    for (const r of rows) { if (r.res === 'W') w++; if (r.hp !== null) { hp += r.hp; hpN++; } if (r.len !== null) { len += r.len; lenN++; } }
    send(res, 200, {
        gen: d.gen, total: rows.length, all: d.nb, offset, limit,
        rows: rows.slice(offset, offset + limit).map(r => decorate(d, r)),
        agg: { win: rate(w, rows.length), hp: hpN ? hp / hpN : null, len: lenN ? len / lenN : null },
    });
}

function apiRun(d, q, res) {
    const id = Math.floor(numParam(q, 'id') ?? -1);
    const s = d.R[id];
    if (!s) return send(res, 404, { error: 'no run #' + q.get('id') });
    let prev = id > 0 ? id - 1 : null, next = id + 1 < d.R.length ? id + 1 : null, pos = null, total = null;
    const ctx = q.get('ctx');
    if (ctx) {
        const list = filterRuns(d, new URLSearchParams(ctx));
        const p = list.findIndex(x => x.id === id);
        if (p >= 0) {
            pos = p; total = list.length;
            prev = p > 0 ? list[p - 1].id : null;
            next = p + 1 < list.length ? list[p + 1].id : null;
        }
    }
    const pr = d.procs[s.p] || {};
    send(res, 200, { gen: d.gen, summary: s, proc: { seed: pr.seed ?? null, local: s.local, cmd: pr.cmd || '' }, battles: d.runs[id], prev, next, pos, total });
}

function apiItem(d, q, res) {
    const g = q.get('g'), name = q.get('n');
    if (!GROUPS.includes(g) || name == null) return send(res, 400, { error: 'bad item' });
    const t = g + ':' + name;
    const P = { n: 0, s: 0, hp: 0, hpN: 0, copies: 0 }, E = { n: 0, s: 0, hp: 0, hpN: 0 };
    const ix = [], vs = new Map(), co = new Map(), acquire = [];
    const rw = { with: { n: 0, won: 0, wins: 0 }, without: { n: 0, won: 0, wins: 0 } };
    d.runs.forEach((run, r) => {
        let first = -1;
        run.forEach((b, i) => {
            const h = numOr(b.hp_diff), dlt = h ?? NaN, sc = score(dlt);
            const x = ix[i] || (ix[i] = { wn: 0, ws: 0, on: 0, os: 0 });
            const c = countOf(itemKeys(b.player, g), name);
            if (c) {
                P.n++; P.s += sc; P.copies += c;
                if (h !== null) { P.hp += h; P.hpN++; }
                x.wn++; x.ws += sc;
                if (first < 0) first = i;
                bump(vs, b.enemy && b.enemy.bug != null ? String(b.enemy.bug) : '?', sc);
                for (const o of new Set(sideTokens(b.player))) if (o !== t) bump(co, o, sc);
            } else { x.on++; x.os += sc; }
            if (countOf(itemKeys(b.enemy, g), name)) {
                E.n++; E.s += score(-dlt);
                if (h !== null) { E.hp -= h; E.hpN++; }
            }
        });
        const s = d.R[r], k = d.tokens[r].has(t) ? rw.with : rw.without;
        k.n++; k.won += s.won ? 1 : 0; k.wins += s.wins;
        if (first >= 0) acquire[first] = (acquire[first] || 0) + 1;
    });
    const runSide = k => ({ n: k.n, pct: rate(k.n, d.R.length), won: rate(k.won, k.n), avgWins: k.n ? k.wins / k.n : null });
    send(res, 200, {
        gen: d.gen, g, name, token: t,
        all: { n: P.n + E.n, win: rate(P.s + E.s, P.n + E.n), ci: ci95(P.s + E.s, P.n + E.n) },
        player: { n: P.n, win: rate(P.s, P.n), ci: ci95(P.s, P.n), hp: P.hpN ? P.hp / P.hpN : null, copies: P.n ? P.copies / P.n : null },
        enemy: { n: E.n, win: rate(E.s, E.n), ci: ci95(E.s, E.n), hp: E.hpN ? E.hp / E.hpN : null },
        runs: { total: d.R.length, with: runSide(rw.with), without: runSide(rw.without) },
        byIndex: ix.map(x => ({ nWith: x.wn, winWith: rate(x.ws, x.wn), nWo: x.on, winWo: rate(x.os, x.on) })),
        acquire: Array.from(acquire, v => v || 0),
        vs: [...vs].map(([bug, a]) => ({ bug, n: a.n, win: rate(a.s, a.n) })),
        co: [...co].map(([tk, a]) => { const [cg, cn] = splitTok(tk); return { token: tk, g: cg, name: cn, n: a.n, pct: rate(a.n, P.n), win: rate(a.s, a.n) }; }),
    });
}

function apiStat(d, q, res) {
    const k = q.get('k');
    if (!d.statKeys.includes(k)) return send(res, 404, { error: 'unknown stat ' + k });
    const xs = [], ys = [], rs = [], ns = [], ix = [];
    d.runs.forEach((run, r) => run.forEach((b, i) => {
        const pv = statOf(b.player, k), ev = statOf(b.enemy, k), h = numOr(b.hp_diff);
        const a = ix[i] || (ix[i] = { ps: 0, pn: 0, es: 0, en: 0 });
        if (pv !== null) { a.ps += pv; a.pn++; }
        if (ev !== null) { a.es += ev; a.en++; }
        if (pv !== null && ev !== null && h !== null) { xs.push(pv - ev); ys.push(h); rs.push(r); ns.push(i + 1); }
    }));
    const m = xs.length;
    let aW = 0, aN = 0, bW = 0, bN = 0;
    for (let i = 0; i < m; i++) {
        if (xs[i] > 0) { aN++; if (ys[i] > 0) aW++; } else if (xs[i] < 0) { bN++; if (ys[i] > 0) bW++; }
    }
    // ~20 bins with about equal counts; equal x values never split across bins
    const order = Array.from({ length: m }, (_, i) => i).sort((a, b) => xs[a] - xs[b]);
    const size = Math.max(1, Math.ceil(m / 20)), bins = [];
    let cur = null;
    for (const j of order) {
        const x = xs[j];
        if (!cur || (cur.n >= size && x !== cur.hi)) bins.push(cur = { lo: x, hi: x, n: 0, sx: 0, w: 0, hp: 0 });
        cur.hi = x; cur.n++; cur.sx += x; cur.w += ys[j] > 0 ? 1 : 0; cur.hp += ys[j];
    }
    const step = Math.ceil(m / MAX_POINTS) || 1, scatter = [];
    for (let i = 0; i < m; i += step) scatter.push({ x: xs[i], y: ys[i], r: rs[i], no: ns[i] });
    send(res, 200, {
        gen: d.gen, k, n: m, r: pearson(xs, ys, m),
        ahead: rate(aW, aN), aheadN: aN, behind: rate(bW, bN), behindN: bN,
        bins: bins.map(b => ({ lo: b.lo, hi: b.hi, n: b.n, x: b.sx / b.n, win: rate(b.w, b.n), hp: b.hp / b.n })),
        byIndex: ix.map(a => ({ p: a.pn ? a.ps / a.pn : null, e: a.en ? a.es / a.en : null })),
        scatter,
    });
}

// ---------------------------------------------------------------- server

function send(res, code, body, type = 'application/json') {
    res.writeHead(code, { 'Content-Type': type, 'Cache-Control': 'no-store' });
    res.end(type === 'application/json' ? JSON.stringify(body) : body);
}
function download(res, name, type, body) {
    res.writeHead(200, { 'Content-Type': type + '; charset=utf-8', 'Content-Disposition': `attachment; filename="${name}"` });
    res.end(body);
}
// same shape as the exe's output (plus procs), so --load reads it back
function sendRaw(res, d, ids) {
    res.writeHead(200, { 'Content-Type': 'application/json', 'Content-Disposition': `attachment; filename="buggin-${ids ? 'selected-' : ''}runs.json"` });
    res.write('{' + (ids ? '"ids":' + JSON.stringify(ids) : '"procs":' + JSON.stringify(d.procs)) + ',"runs":[');
    const list = ids || d.runs.map((_, i) => i);
    list.forEach((id, k) => res.write((k ? ',' : '') + JSON.stringify(d.runs[id])));
    res.end(']}');
}

const API = {
    '/api/overview': (d, q, res) => send(res, 200, { gen: d.gen, ...d.overview, baseline, describe: describe(d) }),
    '/api/runs': apiRuns,
    '/api/battles': apiBattles,
    '/api/run': apiRun,
    '/api/item': apiItem,
    '/api/stat': apiStat,
    '/api/raw': (d, q, res) => sendRaw(res, d, null),
};

const server = http.createServer((req, res) => {
    // only accept requests addressed to this local server (blocks DNS rebinding)
    const host = req.headers.host || '';
    if (host !== `127.0.0.1:${PORT}` && host !== `localhost:${PORT}`) return send(res, 403, { error: 'bad host' });
    const url = new URL(req.url, 'http://127.0.0.1');
    const p = url.pathname;

    if (req.method === 'GET') {
        if (p === '/') return send(res, 200, PAGE, 'text/html; charset=utf-8');
        if (p === '/status') return send(res, 200, status());
        const fn = API[p];
        if (!fn) return send(res, 404, { error: 'not found' });
        if (!data) return send(res, 404, { error: 'no results yet' });
        try { return fn(data, url.searchParams, res); }
        catch (err) { console.error(err); return send(res, 500, { error: err.message }); }
    }

    if (req.method === 'POST') {
        // JSON-only POSTs force a CORS preflight, so other websites can't trigger runs
        if (!(req.headers['content-type'] || '').startsWith('application/json')) return send(res, 415, { error: 'json only' });
        let body = '';
        req.on('data', d => { body += d; });
        req.on('end', () => {
            let msg;
            try { msg = JSON.parse(body || '{}'); } catch { return send(res, 400, { error: 'bad json' }); }
            if (p === '/run') {
                if (job.state === 'running') return send(res, 409, { error: 'already running' });
                try { startJob(msg); send(res, 200, { ok: true }); }
                catch (err) { send(res, 400, { error: err.message }); }
            } else if (p === '/cancel') {
                cancelJob();
                send(res, 200, { ok: true });
            } else if (p === '/baseline') {
                if (msg.action === 'pin' && data) baseline = { ...compact(data), pinned: true };
                else if (msg.action === 'unpin' && baseline) baseline.pinned = false;
                else if (msg.action === 'clear') baseline = null;
                send(res, 200, { ok: true });
            } else send(res, 404, { error: 'not found' });
        });
        return;
    }
    send(res, 404, { error: 'not found' });
});

const shutdown = code => () => {
    for (const c of job.children || []) { try { c.kill(); } catch { /* already gone */ } }
    if (job.dir) fs.rmSync(job.dir, { recursive: true, force: true });
    process.exit(code);
};
process.on('SIGINT', shutdown(130));
process.on('SIGTERM', shutdown(143));

if (LOAD) {
    try { loadFiles(LOAD.split(',').map(f => path.resolve(f))); console.log(`loaded ${data.R.length} runs from ${LOAD}`); }
    catch (err) { console.error('--load failed: ' + err.message); process.exit(1); }
}

server.listen(PORT, '127.0.0.1', () => {
    console.log(`buggin stats: http://127.0.0.1:${PORT}`);
    console.log(`exe: ${EXE}${fs.existsSync(EXE) ? '' : '  (NOT FOUND)'}`);
    console.log(`cwd: ${CWD}`);
});

// ---------------------------------------------------------------- page
// The page's script is the client() function below, inserted with toString(),
// so it is ordinary JS (backticks fine). Never write the closing script tag inside it.

function client() {
    'use strict';
    const W = CFG.WINS_TO_FINISH, TO = CFG.TIMEOUT_S;
    const GROUPS = ['upgrades', 'weapons', 'bug'];
    const GL = { upgrades: 'upgrade', weapons: 'weapon', bug: 'bug' };
    const GLP = { upgrades: 'Upgrades', weapons: 'Weapons', bug: 'Bugs' };
    const RES = { W: 'win', L: 'loss', T: 'tie' };

    const $ = (s, el = document) => el.querySelector(s);
    const ESC = { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' };
    const esc = s => String(s ?? '').replace(/[&<>"']/g, c => ESC[c]);
    const fin = Number.isFinite;
    const fx = (v, d = 1) => fin(v) ? v.toFixed(d) : '–';
    const pc = (v, d = 1) => fin(v) ? v.toFixed(d) + '%' : '–';
    const sg = (v, d = 1) => fin(v) ? (v > 0 ? '+' : '') + v.toFixed(d) : '–';
    const nv = v => typeof v === 'number' ? (fin(v) ? String(Number.isInteger(v) ? v : +v.toFixed(3)) : String(v))
        : v == null ? '–' : esc(typeof v === 'object' ? JSON.stringify(v) : v);
    const go = h => { location.hash = h; };
    const resOf = d => d > 0 ? 'W' : d < 0 ? 'L' : 'T';
    const weaponName = w => typeof w === 'string' ? w : w && w.type != null ? String(w.type) : JSON.stringify(w);
    function itemKeys(side, g) {
        if (!side) return [];
        if (g === 'bug') return side.bug == null ? [] : [String(side.bug)];
        if (g === 'weapons') return (side.weapons || []).map(weaponName);
        return (side.upgrades || []).map(String);
    }
    const counts = list => { const m = new Map(); for (const x of list) m.set(x, (m.get(x) || 0) + 1); return m; };
    const itemHref = (g, n) => '#/item/' + g + '/' + encodeURIComponent(n);
    const splitTok = t => { const k = t.indexOf(':'); return [t.slice(0, k), t.slice(k + 1)]; };
    const tokHref = t => itemHref(...splitTok(t));
    const runHref = (id, no, ctx) => '#/run/' + id + (no ? '/' + no : '') + (ctx ? '?ctx=' + encodeURIComponent(ctx) : '');
    const statHref = k => '#/stat/' + encodeURIComponent(k);
    const chip = (g, n, o = {}) => `<a class="chip ${g}${o.cls ? ' ' + o.cls : ''}" href="${esc(itemHref(g, n))}" title="${esc(o.title || GL[g] + ': ' + n)}">${esc(n)}${o.count > 1 ? ' <small>×' + o.count + '</small>' : ''}</a>`;
    const tokChip = t => { const [g, n] = splitTok(t); return chip(g, n); };
    const badge = c => `<span class="badge ${c}">${RES[c]}</span>`;
    const pips = s => '<span class="pips">' + [...s.seq].map((c, i) =>
        `<a class="pip ${c}" href="${runHref(s.id, i + 1)}" title="Battle ${i + 1}: ${RES[c]}, hp_diff ${sg(s.hps[i], 2)}"></a>`).join('') + '</span>';
    const buildChips = s => (s.bug != null ? chip('bug', s.bug) : '')
        + [...counts(s.weapons)].map(([n, c]) => chip('weapons', n, { count: c })).join('')
        + [...counts(s.upgrades)].map(([n, c]) => chip('upgrades', n, { count: c })).join('');
    const delta = (v, base, unit) => {
        if (!fin(v) || !fin(base)) return '';
        const d = v - base;
        return `<span class="delta ${d > 0 ? 'up' : d < 0 ? 'down' : ''}" title="baseline ${fx(base, 2)}">${d > 0 ? '+' : ''}${d.toFixed(unit === '%' ? 1 : 2)}${unit === '%' ? ' pp' : unit ? ' ' + unit : ''}</span>`;
    };
    const kpi = (title, value, sub, href) => `<div class="kpi">${href ? `<a href="${esc(href)}">` : ''}<div class="t">${title}</div><div class="v">${value}</div>${href ? '</a>' : ''}<div class="s">${sub || ''}</div></div>`;

    async function api(url, body) {
        const init = body === undefined ? {} : { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) };
        const r = await fetch(url, init);
        const j = await r.json().catch(() => ({ error: 'bad response (' + r.status + ')' }));
        if (!r.ok && !j.error) j.error = 'HTTP ' + r.status;
        return j;
    }

    // ------------------------------------------------ charts
    const css = getComputedStyle(document.documentElement);
    const cv = k => css.getPropertyValue(k).trim();
    const COL = { blue: cv('--c-blue'), orange: cv('--c-orange'), win: cv('--c-win'), loss: cv('--c-loss'), tie: cv('--c-tie'), soft: cv('--c-soft') };
    const resCol = c => c === 'W' ? COL.win : c === 'L' ? COL.loss : COL.tie;
    if (window.Chart) {
        Chart.defaults.animation = false;
        Chart.defaults.maintainAspectRatio = false;
        Chart.defaults.color = cv('--muted');
        Chart.defaults.borderColor = cv('--grid');
        Chart.defaults.font.family = 'system-ui, sans-serif';
        Chart.defaults.elements.bar.borderRadius = 3;
        Chart.defaults.elements.line.borderWidth = 2;
        Chart.defaults.elements.point.radius = 2.5;
        Chart.defaults.plugins.legend.labels.boxWidth = 12;
    }
    const charts = new Set();
    function drawChart(canvas, config) {
        if (!canvas) return null;
        if (!window.Chart) { canvas.parentElement.innerHTML = '<p class="note">Chart.js did not load (offline?), charts are unavailable.</p>'; return null; }
        if (canvas._chart) { canvas._chart.destroy(); charts.delete(canvas._chart); }
        const c = new Chart(canvas, config);
        canvas._chart = c;
        charts.add(c);
        return c;
    }
    function destroyCharts() { for (const c of charts) c.destroy(); charts.clear(); }
    // click anywhere in a column (index) or on a point (nearest) to drill down
    function clickable(pick, mode = 'index') {
        const els = (e, ch) => ch.getElementsAtEventForMode(e, mode, { intersect: mode !== 'index' }, true);
        return {
            interaction: { mode, intersect: mode !== 'index' },
            onClick: (e, _, ch) => { const a = els(e, ch); if (a.length) pick(a[0].index, a[0].datasetIndex); },
            onHover: (e, _, ch) => { e.native.target.style.cursor = els(e, ch).length ? 'pointer' : ''; },
        };
    }
    const axisTitle = text => ({ display: true, text });

    // ------------------------------------------------ tables
    // cols: { key, title, num, asc, fmt(v,row), val(row) for sorting, sort:false, tip }
    function tableHtml(cols, rows, sort, rowHref) {
        let h = '<table class="grid"><thead><tr>';
        for (const c of cols) {
            const can = c.sort !== false;
            const arrow = can && sort && sort.key === c.key ? (sort.dir === 'desc' ? ' ▾' : ' ▴') : '';
            h += `<th class="${c.num ? 'num' : ''}${can ? ' sortable' : ''}"${can ? ` data-key="${c.key}"` : ''}${c.tip ? ` title="${esc(c.tip)}"` : ''}>${esc(c.title)}${arrow}</th>`;
        }
        h += '</tr></thead><tbody>';
        for (const r of rows) {
            const href = rowHref && rowHref(r);
            h += href ? `<tr class="link" data-href="${esc(href)}">` : '<tr>';
            for (const c of cols) h += `<td class="${c.num ? 'num' : ''}${c.cls ? ' ' + c.cls : ''}">${c.fmt ? c.fmt(r[c.key], r) : esc(r[c.key])}</td>`;
            h += '</tr>';
        }
        if (!rows.length) h += `<tr><td colspan="${cols.length}" class="empty">Nothing matches.</td></tr>`;
        return h + '</tbody></table>';
    }
    function cmp(x, y, dir) {
        const xn = x == null || (typeof x === 'number' && !fin(x)), yn = y == null || (typeof y === 'number' && !fin(y));
        if (xn || yn) return xn - yn;
        const m = dir === 'desc' ? -1 : 1;
        if (typeof x === 'string' || typeof y === 'string') return m * String(x).localeCompare(String(y), undefined, { numeric: true });
        return m * (x - y);
    }
    function nextSort(sort, key, cols) {
        if (sort.key === key) { sort.dir = sort.dir === 'desc' ? 'asc' : 'desc'; return; }
        const c = cols.find(c => c.key === key);
        sort.key = key;
        sort.dir = c && c.num && !c.asc ? 'desc' : 'asc';
    }
    // client-side sortable table; sort is a mutable {key, dir} so it survives re-renders
    function localTable(el, cols, rows, sort, rowHref, onSorted) {
        const render = () => {
            const c = cols.find(c => c.key === sort.key);
            const get = c && (c.val || (r => r[c.key]));
            const out = c ? rows.slice().sort((a, b) => cmp(get(a), get(b), sort.dir)) : rows;
            el.innerHTML = tableHtml(cols, out, sort, rowHref);
            if (onSorted) onSorted(out);
        };
        el.onclick = e => { const th = e.target.closest('th[data-key]'); if (th) { nextSort(sort, th.dataset.key, cols); render(); } };
        render();
    }

    // ------------------------------------------------ item lookup (datalists)
    let ov = null, itemLabels = new Map();
    function fillLists(o) {
        itemLabels = new Map();
        const opts = [];
        for (const g of GROUPS) for (const n of o.names[g]) {
            const label = n + ' · ' + GL[g];
            itemLabels.set(label, g + ':' + n);
            opts.push(`<option value="${esc(label)}">`);
        }
        $('#itemList').innerHTML = opts.join('');
        $('#jumpList').innerHTML = opts.join('') + o.statKeys.map(k => `<option value="${esc(k + ' · stat')}">`).join('');
    }
    function findToken(text) {
        text = text.trim();
        if (!text) return null;
        if (itemLabels.has(text)) return itemLabels.get(text);
        const low = text.toLowerCase();
        for (const t of itemLabels.values()) if (splitTok(t)[1].toLowerCase() === low) return t;
        for (const [label, t] of itemLabels) if (label.toLowerCase().includes(low)) return t;
        return null;
    }
    async function getOverview() {
        if (!ov || ov.gen !== currentGen) {
            const o = await api('/api/overview');
            if (o.error) throw new Error(o.error);
            ov = o;
            fillLists(o);
        }
        return ov;
    }

    // ------------------------------------------------ server-backed list (runs, battles)
    function mountList(el, cfg, initial, sync) {
        const q = new URLSearchParams(initial);
        el.innerHTML = (cfg.title && sync ? `<h2>${cfg.title}</h2>` : '')
            + '<div class="filters"></div><div class="listbar"></div><div class="tblwrap big"></div><div class="pager"></div><div class="extra"></div>';
        const [F, bar, tbl, pager, extra] = ['.filters', '.listbar', '.tblwrap', '.pager', '.extra'].map(s => $(s, el));
        let req = 0;
        const sortOf = () => ({ key: q.get('sort') || cfg.defaultSort[0], dir: q.get('dir') || cfg.defaultSort[1] });
        const set = (k, v) => { if (v === '' || v == null) q.delete(k); else q.set(k, v); q.delete('offset'); load(); };

        function build() {
            F.innerHTML = cfg.filters.map(f => {
                if (f.type === 'select') {
                    const opts = typeof f.options === 'function' ? f.options() : f.options;
                    return `<label>${f.label} <select data-k="${f.key}">${opts.map(([v, l]) => `<option value="${esc(v)}"${(q.get(f.key) || '') === v ? ' selected' : ''}>${esc(l)}</option>`).join('')}</select></label>`;
                }
                if (f.type === 'range') return `<label class="range">${f.label} <input data-k="min_${f.key}" type="number" step="any" placeholder="min" value="${esc(q.get('min_' + f.key) || '')}">–<input data-k="max_${f.key}" type="number" step="any" placeholder="max" value="${esc(q.get('max_' + f.key) || '')}"></label>`;
                if (f.type === 'number') return `<label>${f.label} <input data-k="${f.key}" type="number" step="1" value="${esc(q.get(f.key) || '')}"></label>`;
                if (f.type === 'check') return `<label><input type="checkbox" data-k="${f.key}"${q.get(f.key) === '1' ? ' checked' : ''}> ${f.label}</label>`;
                if (f.type === 'tokens') return `<div class="tokens"><span>${f.label}</span>${q.getAll(f.key).map(t => {
                    const [g, n] = splitTok(t);
                    return `<span class="chip ${g}">${esc(n)}<button type="button" data-rm="${f.key}" data-t="${esc(t)}" title="remove">×</button></span>`;
                }).join('')}<input list="itemList" placeholder="add item…" data-tin="${f.key}"></div>`;
                return '';
            }).join('') + '<button type="button" data-reset>Reset filters</button>';
        }
        function addTok(inp) {
            if (!inp.value.trim()) return;
            const t = findToken(inp.value), k = inp.dataset.tin;
            if (!t) { inp.classList.add('bad'); return; }
            if (!q.getAll(k).includes(t)) q.append(k, t);
            q.delete('offset');
            build();
            load();
            const again = $(`[data-tin="${k}"]`, F);
            if (again) again.focus();
        }
        F.addEventListener('change', e => {
            const t = e.target;
            if (t.dataset.k) set(t.dataset.k, t.type === 'checkbox' ? (t.checked ? '1' : '') : t.value.trim());
            else if (t.dataset.tin) addTok(t);
        });
        F.addEventListener('input', e => {
            const t = e.target;
            if (!t.dataset.tin) return;
            t.classList.remove('bad');
            if (itemLabels.has(t.value)) addTok(t);
        });
        F.addEventListener('keydown', e => { if (e.key === 'Enter' && e.target.dataset.tin) { e.preventDefault(); addTok(e.target); } });
        F.addEventListener('click', e => {
            const rm = e.target.closest('[data-rm]');
            if (rm) {
                const k = rm.dataset.rm, keep = q.getAll(k).filter(x => x !== rm.dataset.t);
                q.delete(k);
                keep.forEach(x => q.append(k, x));
                q.delete('offset');
                build();
                load();
            } else if (e.target.closest('[data-reset]')) {
                for (const k of [...q.keys()]) if (!['sort', 'dir', 'limit'].includes(k)) q.delete(k);
                build();
                load();
            }
        });
        bar.addEventListener('change', e => { if (e.target.matches('[data-sort]')) { q.set('sort', e.target.value); q.delete('offset'); load(); } });
        bar.addEventListener('click', e => {
            if (!e.target.closest('[data-dir]')) return;
            const s = sortOf();
            q.set('sort', s.key);
            q.set('dir', s.dir === 'desc' ? 'asc' : 'desc');
            q.delete('offset');
            load();
        });
        tbl.addEventListener('click', e => {
            const th = e.target.closest('th[data-key]');
            if (!th) return;
            const s = sortOf();
            nextSort(s, th.dataset.key, cfg.columns(q));
            q.set('sort', s.key);
            q.set('dir', s.dir);
            q.delete('offset');
            load();
        });
        pager.addEventListener('click', e => {
            const b = e.target.closest('[data-off]');
            if (!b) return;
            q.set('offset', b.dataset.off);
            load();
            el.scrollIntoView({ block: 'start' });
        });
        pager.addEventListener('change', e => { if (e.target.matches('[data-lim]')) { q.set('limit', e.target.value); q.delete('offset'); load(); } });

        async function load() {
            const my = ++req;
            if (sync) history.replaceState(null, '', sync + (q.toString() ? '?' + q : ''));
            tbl.classList.add('loading');
            const r = await api(cfg.endpoint + '?' + q);
            if (my !== req || !el.isConnected) return;
            tbl.classList.remove('loading');
            if (r.error) { tbl.innerHTML = `<p class="err">${esc(r.error)}</p>`; bar.innerHTML = pager.innerHTML = ''; return; }
            const s = sortOf(), exp = new URLSearchParams(q);
            exp.delete('offset');
            exp.delete('limit');
            const ex = cfg.endpoint + '?' + exp + (exp.toString() ? '&' : '');
            bar.innerHTML = `<span>${cfg.summary(r, q)}</span><span class="right">
              <label>Sort <select data-sort>${cfg.sorts.map(([k, l]) => `<option value="${k}"${k === s.key ? ' selected' : ''}>${esc(l)}</option>`).join('')}</select></label>
              <button type="button" data-dir>${s.dir === 'desc' ? 'Descending' : 'Ascending'}</button>
              · Export <a href="${esc(ex)}format=csv" download>CSV</a>${cfg.json ? ` <a href="${esc(ex)}format=json" download title="raw battles of these runs; loadable with --load">JSON</a>` : ''}
              ${sync ? '' : ` · <a href="${esc(cfg.full + '?' + exp)}">Open in ${cfg.title}</a>`}</span>`;
            tbl.innerHTML = tableHtml(cfg.columns(q), r.rows, s, row => cfg.rowHref(row, q));
            const from = r.total ? r.offset + 1 : 0, to = Math.min(r.offset + r.limit, r.total);
            const last = Math.max(0, Math.floor((r.total - 1) / r.limit) * r.limit);
            pager.innerHTML = `<button type="button" data-off="0"${r.offset ? '' : ' disabled'}>First</button>
              <button type="button" data-off="${Math.max(0, r.offset - r.limit)}"${r.offset ? '' : ' disabled'}>Prev</button>
              <span>${from}–${to} of ${r.total}</span>
              <button type="button" data-off="${r.offset + r.limit}"${to < r.total ? '' : ' disabled'}>Next</button>
              <button type="button" data-off="${last}"${to < r.total ? '' : ' disabled'}>Last</button>
              <label>Per page <select data-lim>${[25, 50, 100, 250, 500, 1000].map(n => `<option${n === r.limit ? ' selected' : ''}>${n}</option>`).join('')}</select></label>`;
            if (cfg.extra) cfg.extra(extra, r, q);
        }
        build();
        load();
    }

    const ctxOf = q => { const c = new URLSearchParams(q); c.delete('offset'); c.delete('limit'); return c.toString(); };

    const RUNS = {
        title: 'Runs', endpoint: '/api/runs', full: '#/runs', json: true, defaultSort: ['id', 'asc'],
        sorts: [['id', 'Run id'], ['wins', 'Wins'], ['losses', 'Losses'], ['ties', 'Ties'], ['n', 'Battles'], ['avgHp', 'Avg hp_diff'], ['hp', 'Total hp_diff'],
            ['avgLen', 'Avg battle length'], ['len', 'Total length'], ['nUp', 'Final upgrade count'], ['timeouts', 'Timeouts'], ['firstLoss', 'First loss at'], ['seed', 'Seed']],
        filters: [
            { type: 'select', key: 'outcome', label: 'Outcome', options: [['', 'All runs'], ['won', `Reached ${W} wins`], ['lost', `Did not reach ${W}`]] },
            { type: 'range', key: 'wins', label: 'Wins' },
            { type: 'range', key: 'losses', label: 'Losses' },
            { type: 'range', key: 'n', label: 'Battles' },
            { type: 'range', key: 'nUp', label: 'Final upgrades' },
            { type: 'range', key: 'avgHp', label: 'Avg hp_diff' },
            { type: 'range', key: 'firstLoss', label: 'First loss at battle' },
            { type: 'range', key: 'timeouts', label: 'Timeouts' },
            { type: 'number', key: 'seed', label: 'Process seed' },
            { type: 'tokens', key: 'has', label: 'Player had all of' },
            { type: 'tokens', key: 'not', label: 'Player never had' },
        ],
        columns: q => {
            const ctx = ctxOf(q);
            return [
                { key: 'id', title: 'Run', num: true, asc: true, fmt: v => `<a href="${esc(runHref(v, null, ctx))}">#${v}</a>` },
                { key: 'wins', title: 'W', num: true, tip: 'wins', fmt: (v, r) => r.won ? `<b class="tW">${v}</b>` : v },
                { key: 'losses', title: 'L', num: true, tip: 'losses' },
                { key: 'ties', title: 'T', num: true, tip: 'ties' },
                { key: 'n', title: 'Battles', num: true },
                { key: 'seq', title: 'Sequence', sort: false, fmt: (v, r) => pips(r) },
                { key: 'avgHp', title: 'Avg hp_diff', num: true, fmt: v => sg(v, 2) },
                { key: 'avgLen', title: 'Avg len (s)', num: true, fmt: v => fx(v, 1) },
                { key: 'nUp', title: 'Upgr.', num: true, tip: 'final upgrade count' },
                { key: 'build', title: 'Final build', sort: false, cls: 'build', fmt: (v, r) => buildChips(r) },
                { key: 'seed', title: 'Seed', num: true, fmt: (v, r) => v == null ? '–' : `${v}<span class="note">/${r.local}</span>`, tip: 'process seed / run index in that process' },
            ];
        },
        rowHref: (row, q) => runHref(row.id, null, ctxOf(q)),
        summary: r => `<b>${r.total}</b> of ${r.all} runs (${pc(100 * r.total / r.all)}) · reached ${W}: <b>${pc(r.agg.won)}</b> · avg wins ${fx(r.agg.wins, 2)} · avg battles ${fx(r.agg.battles, 2)} · avg hp_diff ${sg(r.agg.hp, 2)}`,
        extra: liftExtra,
    };

    const BATTLES = {
        title: 'Battles', endpoint: '/api/battles', full: '#/battles', defaultSort: ['r', 'asc'],
        sorts: [['r', 'Run'], ['no', 'Battle number'], ['hp', 'hp_diff'], ['len', 'Length'], ['sd', 'Stat difference']],
        filters: [
            { type: 'select', key: 'result', label: 'Result', options: [['', 'Any'], ['W', 'Player win'], ['L', 'Player loss'], ['T', 'Tie']] },
            { type: 'range', key: 'no', label: 'Battle number' },
            { type: 'range', key: 'hp', label: 'hp_diff' },
            { type: 'range', key: 'len', label: 'Length (s)' },
            { type: 'check', key: 'timeout', label: 'Timeouts only' },
            { type: 'number', key: 'run', label: 'Run' },
            { type: 'select', key: 'side', label: 'Item filters apply to', options: [['', 'Player'], ['enemy', 'Enemy'], ['any', 'Either side']] },
            { type: 'tokens', key: 'has', label: 'Has all of' },
            { type: 'tokens', key: 'not', label: 'Has none of' },
            { type: 'tokens', key: 'ehas', label: 'Enemy has all of' },
            { type: 'select', key: 'stat', label: 'Stat difference', options: () => [['', '(none)'], ...ov.statKeys.map(k => [k, k])] },
            { type: 'range', key: 'sd', label: 'Stat diff range' },
        ],
        columns: q => {
            const stat = q.get('stat');
            const cols = [
                { key: 'r', title: 'Run', num: true, asc: true, fmt: v => `<a href="${runHref(v)}">#${v}</a>` },
                { key: 'no', title: 'Battle', num: true, asc: true },
                { key: 'res', title: 'Result', sort: false, fmt: v => badge(v) },
                { key: 'hp', title: 'hp_diff', num: true, fmt: v => sg(v, 2) },
                { key: 'len', title: 'Length (s)', num: true, fmt: v => fx(v, 2) },
                { key: 'pBug', title: 'Player', sort: false, fmt: (v, r) => (v != null ? chip('bug', v) : '') + r.pWeapons.map(w => chip('weapons', w)).join('') },
                { key: 'pUp', title: 'P upgr.', num: true, sort: false },
                { key: 'eBug', title: 'Enemy', sort: false, fmt: (v, r) => (v != null ? chip('bug', v) : '') + r.eWeapons.map(w => chip('weapons', w)).join('') },
                { key: 'eUp', title: 'E upgr.', num: true, sort: false },
            ];
            if (stat) cols.push({ key: 'sd', title: stat + ' diff', num: true, fmt: v => nv(v) });
            return cols;
        },
        rowHref: row => runHref(row.r, row.no),
        summary: r => `<b>${r.total}</b> of ${r.all} battles · player win <b>${pc(r.agg.win)}</b> · avg hp_diff ${sg(r.agg.hp, 2)} · avg length ${fx(r.agg.len, 2)} s`,
    };

    let liftMin = 5;
    const liftSort = { key: 'lift', dir: 'desc' };
    function liftExtra(el, r) {
        if (!r.lift) { el.innerHTML = ''; return; }
        el.innerHTML = `<section><h3>Items in these runs vs all runs</h3>
          <p class="note">Share of the ${r.total} matching runs where the player had the item at some point, against its share of all ${r.all} runs.
          Lift above 1: more common in this selection. Try it with outcome = reached ${W} wins.</p>
          <label>Hide items with fewer than <input type="number" min="0" value="${liftMin}" data-lmin> runs (here or expected)</label>
          <div class="tblwrap"></div></section>`;
        const t = $('.tblwrap', el);
        const draw = () => localTable(t, [
            { key: 'name', title: 'Item', fmt: (v, x) => tokChip(x.token) },
            { key: 'g', title: 'Group', fmt: v => GL[v] },
            { key: 'n', title: 'Runs here', num: true },
            { key: 'expected', title: 'Expected', num: true, fmt: v => fx(v, 1), tip: 'share overall × runs here' },
            { key: 'share', title: 'Share here', num: true, fmt: v => pc(v) },
            { key: 'base', title: 'Share overall', num: true, fmt: v => pc(v) },
            { key: 'lift', title: 'Lift', num: true, fmt: v => fx(v, 2) + '×' },
        ], r.lift.filter(x => Math.max(x.n, x.expected) >= liftMin), liftSort, x => tokHref(x.token));
        $('[data-lmin]', el).onchange = e => { liftMin = +e.target.value || 0; draw(); };
        draw();
    }

    // ------------------------------------------------ views
    async function vOverview(el) {
        const o = ov, b = o.baseline;
        el.innerHTML = `
          <section><h2>Summary</h2><p class="note">${esc(o.describe)}</p>
            <table class="kv" id="summary"></table><div id="baseline" class="note"></div></section>
          <section><h2>By battle number</h2><p class="note">Click a column to list those battles.</p>
            <div class="cols2"><div class="chart"><canvas id="cIdxWin"></canvas></div><div class="chart"><canvas id="cIdxN"></canvas></div></div></section>
          <div class="cols2">
            <section><h2>Wins per run</h2><p class="note">Click a bar to list those runs.</p><div class="chart"><canvas id="cWins"></canvas></div></section>
            <section><h2>Battle length</h2><p class="note">Click a bar to list those battles.</p><div class="chart"><canvas id="cLen"></canvas></div></section>
          </div>
          <section><h2>Highlights</h2><p class="note">Best and worst by win % (owner's perspective, both sides), at least 30 samples.</p><div class="cols3" id="hl"></div></section>`;

        $('#summary').innerHTML = o.summary.map(s => `<tr><td>${esc(s.label)}</td><td><b>${s.href ? `<a href="${s.href}">${esc(s.text)}</a>` : esc(s.text)}</b></td>
          <td>${b && s.value !== null ? delta(s.value, b.summary[s.label], s.unit) : ''}</td></tr>`).join('');
        $('#baseline').innerHTML = b
            ? `Deltas compare with ${b.pinned ? 'pinned baseline' : 'the previous result set'}: ${esc(b.label)}.
               ${b.pinned ? '<button type="button" data-bl="unpin">Unpin</button>' : ''} <button type="button" data-bl="pin">Pin current as baseline</button> <button type="button" data-bl="clear">Clear</button>`
            : `<button type="button" data-bl="pin">Pin current as baseline</button> to compare later runs against this one (otherwise each run compares with the one before).`;
        $('#baseline').onclick = async e => {
            const btn = e.target.closest('[data-bl]');
            if (!btn) return;
            await api('/baseline', { action: btn.dataset.bl });
            ov = null;
            route();
        };

        const ix = o.index, labels = ix.reached.map((_, i) => i + 1);
        const toIdx = i => go(`#/battles?min_no=${i + 1}&max_no=${i + 1}`);
        drawChart($('#cIdxWin'), {
            type: 'line',
            data: { labels, datasets: [{ label: 'Player win %', data: ix.winPct, borderColor: COL.blue, backgroundColor: COL.blue }] },
            options: { ...clickable(toIdx), plugins: { legend: { display: false }, title: { display: true, text: 'Player win % at battle number' },
                tooltip: { callbacks: { afterLabel: c => `battles: ${ix.reached[c.dataIndex]} · avg hp_diff ${sg(ix.avgHp[c.dataIndex], 2)}` } } },
                scales: { y: { min: 0, max: 100, title: axisTitle('win %') }, x: { title: axisTitle('battle number') } } },
        });
        drawChart($('#cIdxN'), {
            type: 'bar',
            data: { labels, datasets: [{ label: 'Battles reached', data: ix.reached, backgroundColor: COL.soft }] },
            options: { ...clickable(toIdx), plugins: { legend: { display: false }, title: { display: true, text: 'Runs that reached battle number' } },
                scales: { x: { title: axisTitle('battle number') } } },
        });
        const wh = o.winsHist;
        drawChart($('#cWins'), {
            type: 'bar',
            data: { labels: wh.map((_, i) => i), datasets: [{ label: 'Runs', data: wh, backgroundColor: wh.map((_, i) => i === W ? COL.win : COL.blue) }] },
            options: { ...clickable(i => go(i === W ? `#/runs?min_wins=${W}` : `#/runs?min_wins=${i}&max_wins=${i}`)),
                plugins: { legend: { display: false } }, scales: { x: { title: axisTitle('wins in run') }, y: { title: axisTitle('runs') } } },
        });
        const lh = o.lengthHist;
        drawChart($('#cLen'), {
            type: 'bar',
            data: { labels: lh.map((_, i) => i === lh.length - 1 ? i + '+ s' : i + '–' + (i + 1)), datasets: [{ label: 'Battles', data: lh, backgroundColor: lh.map((_, i) => i === TO ? COL.orange : COL.blue) }] },
            options: { ...clickable(i => go(i === TO ? `#/battles?min_len=${TO}` : `#/battles?min_len=${i}&max_len=${i}.999`)),
                plugins: { legend: { display: false } }, scales: { x: { title: axisTitle('seconds (last bar: timeout)') }, y: { title: axisTitle('battles') } } },
        });

        $('#hl').innerHTML = GROUPS.map(g => {
            const rows = o.items[g].filter(r => r.n >= 30).sort((a, b) => b.win - a.win);
            const pick = rows.length <= 10 ? rows : [...rows.slice(0, 5), null, ...rows.slice(-5)];
            return `<div><h3>${GLP[g]} <a class="note" href="#/items?g=${g}">all ${o.items[g].length} →</a></h3><ul class="hl">${pick.map(r => r
                ? `<li>${chip(g, r.name)} <b>${pc(r.win)}</b> <span class="note">± ${fx(r.ci)} · n ${r.n}</span>${b && b.items[r.token] ? delta(r.win, b.items[r.token].win, '%') : ''}</li>`
                : '<li class="note">…</li>').join('') || '<li class="note">not enough samples</li>'}</ul></div>`;
        }).join('');
    }

    let itemSort = { key: 'win', dir: 'desc' };
    async function vItems(el, query) {
        const o = ov, b = o.baseline, q = new URLSearchParams(query);
        el.innerHTML = `<h2>Items</h2>
          <div class="filters">
            <label>Group <select id="ig">${GROUPS.map(g => `<option value="${g}">${GLP[g]}</option>`).join('')}</select></label>
            <label>Min samples <input id="imin" type="number" min="0"></label>
            <label>Name contains <input id="iq" type="search"></label>
          </div>
          <p class="note">Win % counts each battle once for every side that owns the item, from the owner's side; a tie is half a win, so 50% is neutral.
            The ± is optimistic because battles in the same run aren't independent. "Runs" is the share of runs where the player had it at some point;
            "Run → ${W}" is how often those runs reached ${W} wins. Click a row or bar for the item's page. The chart follows the table's sort.</p>
          <div class="tblwrap big" id="itbl"></div>
          <div class="chart tall"><canvas id="ichart"></canvas></div>`;
        $('#ig').value = q.get('g') || 'upgrades';
        $('#imin').value = q.get('min') ?? 30;
        $('#iq').value = q.get('q') || '';
        const render = () => {
            const g = $('#ig').value, minN = +$('#imin').value || 0, needle = $('#iq').value.trim().toLowerCase();
            const nq = new URLSearchParams({ g, min: minN });
            if (needle) nq.set('q', needle);
            history.replaceState(null, '', '#/items?' + nq);
            const rows = o.items[g].filter(r => r.n >= minN && (!needle || r.name.toLowerCase().includes(needle)));
            const cols = [
                { key: 'name', title: 'Name', fmt: v => chip(g, v) },
                { key: 'n', title: 'Samples', num: true },
                { key: 'win', title: 'Win %', num: true, fmt: v => pc(v) },
                { key: 'ci', title: '± 95%', num: true, fmt: v => fx(v) },
            ];
            if (b) cols.push({ key: 'd', title: 'Δ baseline', num: true, val: r => b.items[r.token] ? r.win - b.items[r.token].win : null,
                fmt: (v, r) => b.items[r.token] ? delta(r.win, b.items[r.token].win, '%') : '<span class="note">new</span>' });
            cols.push(
                { key: 'pWin', title: 'As player', num: true, fmt: (v, r) => `${pc(v)} <span class="note">${r.pN}</span>` },
                { key: 'eWin', title: 'As enemy', num: true, fmt: (v, r) => `${pc(v)} <span class="note">${r.eN}</span>`, tip: "win % from the enemy's side when the enemy owns it" },
                { key: 'hp', title: 'Avg hp_diff', num: true, fmt: v => sg(v, 2) },
                { key: 'copies', title: 'Avg copies', num: true, fmt: v => fx(v, 2) },
                { key: 'runsPct', title: 'Runs', num: true, fmt: v => pc(v) },
                { key: 'runWon', title: `Run → ${W}`, num: true, fmt: v => pc(v) },
            );
            localTable($('#itbl'), cols, rows, itemSort, r => itemHref(g, r.name), sorted => drawChart($('#ichart'), {
                type: 'bar',
                data: { labels: sorted.map(r => r.name), datasets: [{ label: 'Win %', data: sorted.map(r => r.win), backgroundColor: sorted.map(r => r.win >= 50 ? COL.win : COL.loss) }] },
                options: { ...clickable(i => go(itemHref(g, sorted[i].name))), plugins: { legend: { display: false },
                    tooltip: { callbacks: { afterLabel: c => `± ${fx(sorted[c.dataIndex].ci)}, n = ${sorted[c.dataIndex].n}` } } },
                    scales: { y: { min: 0, max: 100, title: axisTitle('win %') } } },
            }));
        };
        $('#ig').onchange = $('#imin').onchange = render;
        $('#iq').oninput = render;
        render();
    }

    let statSort = { key: 'r', dir: 'desc' };
    async function vStats(el) {
        el.innerHTML = `<h2>Stat impact</h2><p class="note">Per battle: the player's stat minus the enemy's, against hp_diff. Click a row for win % by difference, the stat across battle numbers and a clickable scatter.</p><div class="tblwrap big"></div>`;
        localTable($('.tblwrap', el), [
            { key: 'stat', title: 'Stat (player − enemy)', fmt: v => `<a href="${statHref(v)}">${esc(v)}</a>` },
            { key: 'r', title: 'Correlation with hp_diff', num: true, fmt: v => fx(v, 3) },
            { key: 'ahead', title: 'Player win % when ahead', num: true, fmt: v => pc(v) },
            { key: 'aheadN', title: 'n ahead', num: true },
            { key: 'behind', title: 'Player win % when behind', num: true, fmt: v => pc(v) },
            { key: 'behindN', title: 'n behind', num: true },
        ], ov.stats, statSort, r => statHref(r.stat));
    }

    async function vStat(el, k, alive) {
        const s = await api('/api/stat?k=' + encodeURIComponent(k));
        if (!alive()) return;
        if (s.error) { el.innerHTML = `<p class="err">${esc(s.error)}</p>`; return; }
        el.innerHTML = `<h2>Stat: <select id="statSel">${ov.statKeys.map(x => `<option${x === k ? ' selected' : ''}>${esc(x)}</option>`).join('')}</select></h2>
          <div class="kpis">
            ${kpi('Correlation with hp_diff', fx(s.r, 3), `${s.n} battles`)}
            ${kpi('Player win % when ahead', pc(s.ahead), `${s.aheadN} battles`, `#/battles?stat=${encodeURIComponent(k)}&min_sd=0.000001`)}
            ${kpi('Player win % when behind', pc(s.behind), `${s.behindN} battles`, `#/battles?stat=${encodeURIComponent(k)}&max_sd=-0.000001`)}
          </div>
          <div class="cols2">
            <section><h3>Player win % by ${esc(k)} difference</h3><p class="note">Battles split into ~20 bins of similar size. Click a point to list that bin's battles.</p><div class="chart"><canvas id="cBins"></canvas></div></section>
            <section><h3>Average ${esc(k)} by battle number</h3><p class="note">Click to list battles at that number.</p><div class="chart"><canvas id="cSI"></canvas></div></section>
          </div>
          <section><h3>Scatter</h3><p class="note">${s.scatter.length < s.n ? `Every ${Math.ceil(s.n / s.scatter.length)}th battle shown. ` : ''}Click a point to open that battle.</p><div class="chart tall"><canvas id="cSc"></canvas></div></section>`;
        $('#statSel').onchange = e => go(statHref(e.target.value));
        const ek = encodeURIComponent(k);
        drawChart($('#cBins'), {
            type: 'line',
            data: { labels: s.bins.map(b => b.lo === b.hi ? nv(b.lo) : nv(b.lo) + ' … ' + nv(b.hi)), datasets: [{ label: 'Player win %', data: s.bins.map(b => b.win), borderColor: COL.blue, backgroundColor: COL.blue }] },
            options: { ...clickable(i => go(`#/battles?stat=${ek}&min_sd=${s.bins[i].lo}&max_sd=${s.bins[i].hi}`)),
                plugins: { legend: { display: false }, tooltip: { callbacks: { afterLabel: c => `n = ${s.bins[c.dataIndex].n} · avg hp_diff ${sg(s.bins[c.dataIndex].hp, 2)}` } } },
                scales: { y: { min: 0, max: 100, title: axisTitle('player win %') }, x: { title: axisTitle('player − enemy') } } },
        });
        drawChart($('#cSI'), {
            type: 'line',
            data: { labels: s.byIndex.map((_, i) => i + 1), datasets: [
                { label: 'Player', data: s.byIndex.map(a => a.p), borderColor: COL.blue, backgroundColor: COL.blue },
                { label: 'Enemy', data: s.byIndex.map(a => a.e), borderColor: COL.orange, backgroundColor: COL.orange },
            ] },
            options: { ...clickable(i => go(`#/battles?stat=${ek}&min_no=${i + 1}&max_no=${i + 1}`)), scales: { x: { title: axisTitle('battle number') }, y: { title: axisTitle('average ' + k) } } },
        });
        drawChart($('#cSc'), {
            type: 'scatter',
            data: { datasets: [{ label: k + ' diff vs hp_diff', data: s.scatter, pointRadius: 2, backgroundColor: COL.blue + '99' }] },
            options: { ...clickable(i => go(runHref(s.scatter[i].r, s.scatter[i].no)), 'nearest'),
                plugins: { legend: { display: false }, tooltip: { callbacks: { label: c => { const p = s.scatter[c.dataIndex]; return `run #${p.r} battle ${p.no}: diff ${nv(p.x)}, hp_diff ${sg(p.y, 2)}`; } } } },
                scales: { x: { title: axisTitle('player ' + k + ' − enemy ' + k) }, y: { title: axisTitle('hp_diff') } } },
        });
    }

    let itemCoSort = { key: 'n', dir: 'desc' }, itemVsSort = { key: 'n', dir: 'desc' }, coMin = 10;
    async function vItem(el, g, name, alive) {
        const it = await api('/api/item?g=' + encodeURIComponent(g) + '&n=' + encodeURIComponent(name));
        if (!alive()) return;
        if (it.error) { el.innerHTML = `<p class="err">${esc(it.error)}</p>`; return; }
        const b = ov.baseline && ov.baseline.items[it.token], t = encodeURIComponent(it.token);
        const list = (ov.items[g] || []).slice().sort((a, b) => a.name.localeCompare(b.name));
        const at = list.findIndex(r => r.name === name);
        const prev = at > 0 ? list[at - 1] : null, next = at >= 0 && at + 1 < list.length ? list[at + 1] : null;
        el.innerHTML = `<div class="runhead">
            <a class="btn${prev ? '' : ' disabled'}" href="${prev ? esc(itemHref(g, prev.name)) : '#'}">← ${prev ? esc(prev.name) : ''}</a>
            <h2><span class="note">${GL[g]}</span> ${esc(name)}</h2>
            <a class="btn${next ? '' : ' disabled'}" href="${next ? esc(itemHref(g, next.name)) : '#'}">${next ? esc(next.name) : ''} →</a>
            <a class="note" href="#/items?g=${g}">all ${GLP[g].toLowerCase()}</a></div>
          ${it.all.n ? '' : '<p class="err">Nobody had this item in the current results.</p>'}
          <div class="kpis">
            ${kpi('Win % (owner, both sides)', pc(it.all.win) + ` <small>± ${fx(it.all.ci)}</small>`, `n = ${it.all.n}${b ? ' · ' + delta(it.all.win, b.win, '%') : ''}`)}
            ${kpi('Player win % when player has it', pc(it.player.win), `${it.player.n} battles · avg hp_diff ${sg(it.player.hp, 2)} · ${fx(it.player.copies, 2)} copies`, `#/battles?has=${t}`)}
            ${kpi('Enemy win % when enemy has it', pc(it.enemy.win), `${it.enemy.n} battles · avg hp_diff for enemy ${sg(it.enemy.hp, 2)}`, `#/battles?side=enemy&has=${t}`)}
            ${kpi('Runs with it', pc(it.runs.with.pct), `${it.runs.with.n} of ${it.runs.total} runs`, `#/runs?has=${t}`)}
            ${kpi(`Those runs reaching ${W} wins`, pc(it.runs.with.won), `vs ${pc(it.runs.without.won)} without it`, `#/runs?has=${t}&outcome=won`)}
            ${kpi('Avg wins per run', fx(it.runs.with.avgWins, 2), `vs ${fx(it.runs.without.avgWins, 2)} without it`)}
          </div>
          <div class="cols2">
            <section><h3>Player win % by battle number</h3><p class="note">Player has it vs doesn't. Click to list the battles with it.</p><div class="chart"><canvas id="cIx"></canvas></div></section>
            <section><h3>When the player first had it</h3><p class="note">Runs by the first battle number where the player owned it.</p><div class="chart"><canvas id="cAcq"></canvas></div></section>
          </div>
          <div class="cols2">
            <section><h3>${g === 'bug' ? 'Matchups' : 'Against enemy bugs'}</h3><p class="note">Player has it, by the enemy's bug.</p><div id="tVs" class="tblwrap"></div></section>
            <section><h3>Often together with</h3><p class="note">Other player items in battles where the player had this one. <label>Min battles <input type="number" min="0" id="coMin" value="${coMin}"></label></p><div id="tCo" class="tblwrap"></div></section>
          </div>
          <section><h3>Runs where the player had it</h3><div id="iRuns"></div></section>`;

        const bi = it.byIndex;
        drawChart($('#cIx'), {
            type: 'line',
            data: { labels: bi.map((_, i) => i + 1), datasets: [
                { label: 'With it', data: bi.map(x => x.winWith), borderColor: COL.blue, backgroundColor: COL.blue },
                { label: 'Without it', data: bi.map(x => x.winWo), borderColor: COL.tie, backgroundColor: COL.tie, borderDash: [5, 4] },
            ] },
            options: { ...clickable(i => go(`#/battles?has=${t}&min_no=${i + 1}&max_no=${i + 1}`)),
                plugins: { tooltip: { callbacks: { afterLabel: c => 'n = ' + (c.datasetIndex ? bi[c.dataIndex].nWo : bi[c.dataIndex].nWith) } } },
                scales: { y: { min: 0, max: 100, title: axisTitle('player win %') }, x: { title: axisTitle('battle number') } } },
        });
        drawChart($('#cAcq'), {
            type: 'bar',
            data: { labels: it.acquire.map((_, i) => i + 1), datasets: [{ label: 'Runs', data: it.acquire, backgroundColor: COL.blue }] },
            options: { plugins: { legend: { display: false } }, scales: { x: { title: axisTitle('battle number') }, y: { title: axisTitle('runs') } } },
        });
        localTable($('#tVs'), [
            { key: 'bug', title: 'Enemy bug', fmt: v => v === '?' ? '?' : chip('bug', v) },
            { key: 'n', title: 'Battles', num: true },
            { key: 'win', title: 'Player win %', num: true, fmt: v => pc(v) },
        ], it.vs, itemVsSort, r => `#/battles?has=${t}&ehas=${encodeURIComponent('bug:' + r.bug)}`);
        const drawCo = () => localTable($('#tCo'), [
            { key: 'name', title: 'Item', fmt: (v, r) => chip(r.g, v) },
            { key: 'g', title: 'Group', fmt: v => GL[v] },
            { key: 'n', title: 'Battles', num: true },
            { key: 'pct', title: 'Share', num: true, fmt: v => pc(v) },
            { key: 'win', title: 'Player win % together', num: true, fmt: v => pc(v) },
        ], it.co.filter(r => r.n >= coMin), itemCoSort, r => tokHref(r.token));
        $('#coMin').onchange = e => { coMin = +e.target.value || 0; drawCo(); };
        drawCo();
        mountList($('#iRuns'), RUNS, new URLSearchParams({ has: it.token, sort: 'wins', dir: 'desc', limit: '25' }), null);
    }

    // run view state that survives switching runs
    let runShow = '', runCompact = false, runStat = '', runCache = null;
    async function vRun(el, id, no, query, alive) {
        const ctx = query.get('ctx') || '';
        const key = currentGen + ':' + id + ':' + ctx;
        let r = runCache && runCache.key === key ? runCache.r : null;
        if (!r) {
            r = await api('/api/run?id=' + id + (ctx ? '&ctx=' + encodeURIComponent(ctx) : ''));
            if (!alive()) return;
            if (r.error) { el.innerHTML = `<p class="err">${esc(r.error)}</p>`; return; }
            runCache = { key, r };
        }
        const s = r.summary, B = r.battles;
        const nav = rid => rid == null ? '#' : runHref(rid, null, ctx);
        if (!runStat || !ov.statKeys.includes(runStat)) runStat = ov.statKeys[0] || '';

        // build progression: what changed on the player between battles
        const prog = [];
        B.forEach((b, i) => {
            const diff = g => {
                const cur = counts(itemKeys(b.player, g)), was = i ? counts(itemKeys(B[i - 1].player, g)) : new Map();
                const gained = [], lost = [];
                for (const [n, c] of cur) if (c > (was.get(n) || 0)) gained.push(chip(g, n, { count: c - (was.get(n) || 0) }));
                for (const [n, c] of was) if (c > (cur.get(n) || 0)) lost.push(chip(g, n, { count: c - (cur.get(n) || 0) }));
                return [gained, lost];
            };
            const parts = GROUPS.map(diff);
            const gained = parts.flatMap(p => p[0]), lost = parts.flatMap(p => p[1]);
            if (i === 0 || gained.length || lost.length) prog.push({ no: i + 1, res: resOf(b.hp_diff), gained: gained.join(''), lost: lost.join('') });
        });

        el.innerHTML = `<div class="runview">
          <div class="runhead">
            <a class="btn${r.prev == null ? ' disabled' : ''}" href="${esc(nav(r.prev))}" title="previous run (←)">← Prev</a>
            <h2>Run #${s.id}</h2>
            <a class="btn${r.next == null ? ' disabled' : ''}" href="${esc(nav(r.next))}" title="next run (→)">Next →</a>
            <span class="note">${r.pos != null ? `${r.pos + 1} of ${r.total} in <a href="#/runs?${esc(ctx)}">this list</a>` : `<a href="#/runs">all runs</a>`}
              · keys: ← → runs, j k battles</span>
          </div>
          <table class="kv">
            <tr><td>Result</td><td><b class="${s.won ? 'tW' : 'tL'}">${s.won ? `Reached ${W} wins` : `Ended with ${s.wins} wins`}</b> · ${s.wins} W / ${s.losses} L / ${s.ties} T in ${s.n} battles${s.firstLoss ? ` · first loss at battle ${s.firstLoss}` : ''}</td></tr>
            <tr><td>Battles</td><td>${pips(s)}</td></tr>
            <tr><td>hp_diff</td><td>avg ${sg(s.avgHp, 2)} · total ${sg(s.hp, 1)}</td></tr>
            <tr><td>Length</td><td>${fx(s.len, 1)} s total · avg ${fx(s.avgLen, 1)} s · ${s.timeouts} timeouts</td></tr>
            <tr><td>Origin</td><td>${r.proc.seed != null ? `process seed ${r.proc.seed}, ` : ''}run index ${r.proc.local} in that process's output</td></tr>
            ${r.proc.cmd ? `<tr><td>Command</td><td><code>${esc(r.proc.cmd)}</code> <button type="button" data-copy="${esc(r.proc.cmd)}">Copy</button></td></tr>` : ''}
            <tr><td>Final build</td><td>${buildChips(s)}</td></tr>
          </table>
          <div class="cols2">
            <section><h3>hp_diff per battle</h3><div class="chart short"><canvas id="cHp"></canvas></div></section>
            <section><h3><select id="rStat">${ov.statKeys.map(k => `<option${k === runStat ? ' selected' : ''}>${esc(k)}</option>`).join('')}</select> over the run</h3><div class="chart short"><canvas id="cRS"></canvas></div></section>
          </div>
          <section><h3>Build progression</h3><div class="tblwrap" id="prog"></div></section>
          <div class="toolbar">
            <label>Show <select id="bShow"><option value="">all battles</option><option value="W">wins</option><option value="L">losses</option><option value="T">ties</option></select></label>
            <label><input type="checkbox" id="bCompact"> Hide stat comparison</label>
            <button type="button" id="dlRun">Download run JSON</button>
            <button type="button" data-copy="${esc(JSON.stringify(B))}">Copy run JSON</button>
          </div>
          <div id="battles" class="battles">${B.map((b, i) => battleCard(b, i, i ? B[i - 1] : null, s.id, ctx)).join('')}</div>
        </div>`;
        const root = el.firstElementChild;

        let cur = no || 0;
        const toBattle = (n, smooth) => {
            const c = document.getElementById('b-' + n);
            if (!c) return;
            root.querySelectorAll('.battle.hl').forEach(x => x.classList.remove('hl'));
            c.classList.add('hl');
            c.scrollIntoView({ behavior: smooth ? 'smooth' : 'auto', block: 'start' });
            cur = n;
            history.replaceState(null, '', runHref(s.id, n, ctx));
        };
        // links/rows pointing at a battle of this run scroll instead of re-rendering
        const sameRun = href => { const m = /^#\/run\/(\d+)\/(\d+)/.exec(href || ''); return m && +m[1] === s.id ? +m[2] : 0; };
        root.addEventListener('click', e => {
            if (e.ctrlKey || e.metaKey || e.shiftKey) return;
            const a = e.target.closest('a[href]'), tr = !a && e.target.closest('tr[data-href]');
            const n = sameRun(a ? a.getAttribute('href') : tr ? tr.dataset.href : '');
            if (n) { e.preventDefault(); e.stopPropagation(); toBattle(n, true); }
        });
        root.addEventListener('toggle', e => {
            const d = e.target;
            if (d.dataset && d.dataset.raw != null && d.open && !d.dataset.done) { d.dataset.done = 1; $('pre', d).textContent = JSON.stringify(B[+d.dataset.raw], null, 2); }
        }, true);

        const bs = $('#battles', root), applyView = () => { bs.className = 'battles' + (runShow ? ' only-' + runShow : '') + (runCompact ? ' compact' : ''); };
        $('#bShow', root).value = runShow;
        $('#bCompact', root).checked = runCompact;
        $('#bShow', root).onchange = e => { runShow = e.target.value; applyView(); };
        $('#bCompact', root).onchange = e => { runCompact = e.target.checked; applyView(); };
        applyView();
        $('#dlRun', root).onclick = () => {
            const a = document.createElement('a');
            a.href = URL.createObjectURL(new Blob([JSON.stringify(B, null, 2)], { type: 'application/json' }));
            a.download = `buggin-run-${s.id}.json`;
            a.click();
            setTimeout(() => URL.revokeObjectURL(a.href), 1000);
        };

        $('#prog', root).innerHTML = tableHtml([
            { key: 'no', title: 'Battle', num: true, fmt: v => `<a href="${runHref(s.id, v, ctx)}">${v}</a>` },
            { key: 'res', title: 'Result', fmt: v => badge(v) },
            { key: 'gained', title: 'Gained (battle 1: starting build)', fmt: v => v || '' },
            { key: 'lost', title: 'Lost', fmt: v => v || '' },
        ], prog, null, x => runHref(s.id, x.no, ctx));

        const labels = B.map((_, i) => i + 1);
        drawChart($('#cHp', root), {
            type: 'bar',
            data: { labels, datasets: [{ label: 'hp_diff', data: B.map(b => b.hp_diff), backgroundColor: B.map(b => resCol(resOf(b.hp_diff))) }] },
            options: { ...clickable(i => toBattle(i + 1, true)), plugins: { legend: { display: false } }, scales: { x: { title: axisTitle('battle') } } },
        });
        const drawStat = () => drawChart($('#cRS', root), {
            type: 'line',
            data: { labels, datasets: [
                { label: 'Player', data: B.map(b => b.player && b.player.stats ? b.player.stats[runStat] : null), borderColor: COL.blue, backgroundColor: COL.blue },
                { label: 'Enemy', data: B.map(b => b.enemy && b.enemy.stats ? b.enemy.stats[runStat] : null), borderColor: COL.orange, backgroundColor: COL.orange },
            ] },
            options: { ...clickable(i => toBattle(i + 1, true)), scales: { x: { title: axisTitle('battle') } } },
        });
        $('#rStat', root).onchange = e => { runStat = e.target.value; drawStat(); };
        if (runStat) drawStat();

        keys = {
            ArrowLeft: () => r.prev != null && go(nav(r.prev)),
            ArrowRight: () => r.next != null && go(nav(r.next)),
            j: () => toBattle(Math.min(B.length, cur + 1), true),
            k: () => toBattle(Math.max(1, cur - 1), true),
        };
        if (no) requestAnimationFrame(() => toBattle(no, false));
    }

    function battleCard(b, i, prevB, runId, ctx) {
        const no = i + 1, c = resOf(b.hp_diff), p = b.player || {}, e = b.enemy || {};
        const extraKeys = Object.keys(b).filter(k => !['player', 'enemy', 'hp_diff', 'length_seconds'].includes(k));
        const ps = p.stats || {}, es = e.stats || {};
        const keys = [...new Set([...Object.keys(ps), ...Object.keys(es)])];
        let vs = '';
        for (const k of keys) {
            const a = ps[k], z = es[k], an = typeof a === 'number' && fin(a), zn = typeof z === 'number' && fin(z);
            const m = Math.max(an ? Math.abs(a) : 0, zn ? Math.abs(z) : 0) || 1;
            vs += `<div class="pv${an && zn && a > z ? ' hi' : ''}"><span class="bar" style="width:${an ? 100 * Math.abs(a) / m : 0}%"></span><span class="v">${nv(a)}</span></div>`
                + `<a class="vk" href="${statHref(k)}" title="stat page">${esc(k)}</a>`
                + `<div class="ev${an && zn && z > a ? ' hi' : ''}"><span class="bar" style="width:${zn ? 100 * Math.abs(z) / m : 0}%"></span><span class="v">${nv(z)}</span></div>`;
        }
        return `<div class="battle ${c}" id="b-${no}">
          <div class="bhead"><a href="${runHref(runId, no, ctx)}"><b>Battle ${no}</b></a> ${badge(c)}
            <span>hp_diff <b>${sg(b.hp_diff, 2)}</b></span>
            <span>${fx(b.length_seconds, 2)} s${b.length_seconds >= TO ? ' <span class="badge T">timeout</span>' : ''}</span>
            ${extraKeys.map(k => `<span class="note">${esc(k)}: ${nv(b[k])}</span>`).join(' ')}
            <a class="note right" href="#/battles?min_no=${no}&max_no=${no}">all battle ${no}s →</a></div>
          <div class="sides">${sidePanel(p, 'Player', 'player', prevB && prevB.player)}${sidePanel(e, 'Enemy', 'enemy', null)}</div>
          ${keys.length ? `<div class="vs"><div class="vh pvh">player</div><div class="vh">stat</div><div class="vh">enemy</div>${vs}</div>` : ''}
          <details data-raw="${i}"><summary>Raw JSON</summary><pre></pre></details>
        </div>`;
    }

    function sidePanel(side, title, cls, prevSide) {
        const was = prevSide ? counts(itemKeys(prevSide, 'upgrades')) : null;
        const ups = counts(itemKeys(side, 'upgrades'));
        const row = (k, v) => `<div class="r"><span class="note">${k}</span><span>${v}</span></div>`;
        const weapons = (side.weapons || []).map(w => {
            const extra = w && typeof w === 'object' ? Object.entries(w).filter(([k]) => k !== 'type').map(([k, v]) => esc(k) + ' ' + nv(v)).join(', ') : '';
            return chip('weapons', weaponName(w), { title: typeof w === 'object' ? JSON.stringify(w) : '' }) + (extra ? `<small class="note">${extra}</small> ` : '');
        }).join('');
        const others = Object.keys(side).filter(k => !['bug', 'weapons', 'upgrades', 'stats'].includes(k));
        return `<div class="side ${cls}"><h4>${title}</h4>
          ${row('Bug', side.bug != null ? chip('bug', String(side.bug)) : '–')}
          ${row('Weapons', weapons || '–')}
          ${row(`Upgrades (${(side.upgrades || []).length})`, [...ups].map(([n, c]) => chip('upgrades', n, { count: c, cls: was && c > (was.get(n) || 0) ? 'new' : '' })).join('') || '–')}
          ${others.map(k => row(esc(k), nv(side[k]))).join('')}
        </div>`;
    }

    // ------------------------------------------------ router
    let routeNo = 0, keys = null, currentGen = -1;
    function parseHash() {
        const h = location.hash.replace(/^#/, '') || '/';
        const qi = h.indexOf('?');
        const path = qi < 0 ? h : h.slice(0, qi);
        const parts = path.split('/').filter(Boolean).map(x => { try { return decodeURIComponent(x); } catch { return x; } });
        return { parts, query: new URLSearchParams(qi < 0 ? '' : h.slice(qi + 1)) };
    }
    async function route() {
        const my = ++routeNo, alive = () => my === routeNo;
        keys = null;
        const { parts, query } = parseHash();
        const sec = { run: 'runs', item: 'items', stat: 'stats' }[parts[0]] || parts[0] || '';
        document.querySelectorAll('nav a[data-nav]').forEach(a => a.classList.toggle('on', a.dataset.nav === sec));
        const el = $('#view');
        if (!currentGen) { destroyCharts(); el.innerHTML = '<p class="empty big">No results yet. Set the run options above and press Run.</p>'; return; }
        const slow = setTimeout(() => { if (alive()) el.classList.add('loading'); }, 150);
        try {
            await getOverview();
            if (!alive()) return;
            destroyCharts();
            switch (parts[0] || '') {
                case '': await vOverview(el); break;
                case 'runs': mountList(el, RUNS, query, '#/runs'); break;
                case 'battles': mountList(el, BATTLES, query, '#/battles'); break;
                case 'items': await vItems(el, query); break;
                case 'stats': await vStats(el); break;
                case 'run': await vRun(el, +parts[1], parts[2] ? +parts[2] : 0, query, alive); break;
                case 'item': await vItem(el, parts[1], parts.slice(2).join('/'), alive); break;
                case 'stat': await vStat(el, parts.slice(1).join('/'), alive); break;
                default: el.innerHTML = '<p>Unknown page. <a href="#/">Overview</a></p>';
            }
        } catch (err) {
            if (alive()) el.innerHTML = `<p class="err">${esc(err && err.message || err)}</p>`;
        } finally {
            clearTimeout(slow);
            if (alive()) el.classList.remove('loading');
        }
        if (alive() && !(parts[0] === 'run' && parts[2])) window.scrollTo(0, 0);
    }
    window.addEventListener('hashchange', route);

    document.addEventListener('keydown', e => {
        if (!keys || e.ctrlKey || e.metaKey || e.altKey || e.target.closest('input, select, textarea')) return;
        const f = keys[e.key];
        if (f) { e.preventDefault(); f(); }
    });
    document.addEventListener('click', e => {
        const cp = e.target.closest('[data-copy]');
        if (cp) {
            const label = cp.textContent;
            navigator.clipboard.writeText(cp.dataset.copy).then(() => { cp.textContent = 'Copied'; setTimeout(() => { cp.textContent = label; }, 1200); },
                () => { cp.textContent = 'Copy failed'; });
            return;
        }
        if (e.target.closest('a, button, input, select, label, summary, th') || String(getSelection())) return;
        const tr = e.target.closest('tr[data-href]');
        if (!tr) return;
        if (e.ctrlKey || e.metaKey) window.open(tr.dataset.href, '_blank');
        else go(tr.dataset.href);
    });

    // ------------------------------------------------ header: jump box, simulation controls, status
    const jump = () => {
        const inp = $('#jumpIn'), v = inp.value.trim();
        if (!v) return;
        let href = null;
        if (/^#?\d+$/.test(v)) href = runHref(+v.replace('#', ''));
        else if (v.endsWith(' · stat')) href = statHref(v.slice(0, -' · stat'.length));
        else if (ov && ov.statKeys.includes(v)) href = statHref(v);
        else { const t = findToken(v); if (t) href = tokHref(t); }
        if (!href) { inp.classList.add('bad'); return; }
        inp.value = '';
        inp.classList.remove('bad');
        go(href);
    };
    $('#jump').onsubmit = e => { e.preventDefault(); jump(); };
    $('#jumpIn').oninput = e => { e.target.classList.remove('bad'); if (itemLabels.has(e.target.value) || e.target.value.endsWith(' · stat')) jump(); };

    let pollTimer = 0, polling = false, pollAgain = false, firstStatus = true;
    async function poll() {
        if (polling) { pollAgain = true; return; }
        polling = true;
        clearTimeout(pollTimer);
        let s = null;
        try { s = await api('/status'); } catch { $('#status').textContent = 'server unreachable'; }
        polling = false;
        if (s && !s.error) {
            setStatus(s);
            if (firstStatus) { firstStatus = false; initForm(s); }
            if (s.gen !== currentGen) { currentGen = s.gen; ov = null; runCache = null; route(); }
        }
        pollTimer = setTimeout(poll, pollAgain ? 0 : s && s.state === 'running' ? 500 : 2000);
        pollAgain = false;
    }
    function initForm(s) {
        $('#exe').textContent = s.exe;
        $('#cwd').textContent = s.cwd;
        $('#processes').value = s.cpus;
        $('#sim').open = !s.data || s.state === 'running';
        if (s.params) {
            $('#runs').value = s.params.runs;
            $('#processes').value = s.params.processes;
            $('#seed').value = s.params.seed;
            $('#extra').value = s.params.extra;
        }
    }
    function setStatus(s) {
        $('#run').disabled = s.state === 'running';
        $('#cancel').disabled = s.state !== 'running';
        $('#commands').textContent = (s.commands || []).join('\n');
        const t = fx(s.elapsed, 1) + ' s';
        const st = { idle: '', running: `Running: ${s.finished}/${s.total} processes, ${t}`, done: `Last run took ${t}`, cancelled: 'Last run cancelled', error: 'Last run failed' }[s.state] ?? s.state;
        $('#status').innerHTML = (st ? `<span class="st-${s.state}">${esc(st)}</span> · ` : '') + (s.data ? `${s.data.runs} runs, ${s.data.battles} battles` : 'no data');
        const errs = (s.errors || []).map(e =>
            (e.seed !== undefined ? 'seed ' + e.seed + ': exit code ' + e.code + (e.signal ? ', signal ' + e.signal : '') + '\n' : '') + (e.stderr || '')).join('\n\n');
        $('#errors').textContent = errs;
        $('#errors').hidden = !errs;
        if (errs) $('#sim').open = true;
    }
    $('#run').onclick = async () => {
        const r = await api('/run', { runs: +$('#runs').value, processes: +$('#processes').value, seed: +$('#seed').value, extra: $('#extra').value });
        if (r.error) { $('#status').textContent = r.error; return; }
        poll();
    };
    $('#cancel').onclick = async () => { await api('/cancel', {}); poll(); };
    $('#runOpts').onkeydown = e => { if (e.key === 'Enter' && e.target.matches('input')) $('#run').click(); };

    poll();
}

const PAGE = `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>buggin stats</title>
<script src="https://cdn.jsdelivr.net/npm/chart.js@4/dist/chart.umd.min.js"></script>
<style>
  :root {
    color-scheme: light;
    --bg: #ffffff; --fg: #191919; --muted: #666666; --line: #e2e2e5; --grid: #ececef; --panel: #f5f5f7; --hl: #fff4d1;
    --accent: #1f6fcc; --c-blue: #257de0; --c-orange: #f47230; --c-win: #008a17; --c-loss: #ec4647; --c-tie: #8c8c8c; --c-soft: #9bbfea;
  }
  @media (prefers-color-scheme: dark) {
    :root {
      color-scheme: dark;
      --bg: #191919; --fg: #efefef; --muted: #9c9c9c; --line: #34353a; --grid: #2b2c30; --panel: #222326; --hl: #3a3320;
      --accent: #5aa2f2; --c-blue: #338ced; --c-orange: #e76624; --c-win: #0aac23; --c-loss: #eb6263; --c-tie: #8a8a8a; --c-soft: #2f5a8c;
    }
  }
  * { box-sizing: border-box; }
  body { font: 14px/1.45 system-ui, sans-serif; margin: 0; background: var(--bg); color: var(--fg); }
  a { color: var(--accent); text-decoration: none; }
  a:hover { text-decoration: underline; }
  h2 { margin: 8px 0 12px; } h3 { margin: 6px 0 8px; font-size: 15px; } h4 { margin: 0 0 6px; }
  section { margin: 24px 0; }
  code { font-size: 12px; word-break: break-all; }
  input, select, button { font: inherit; color: inherit; background: var(--bg); border: 1px solid var(--line); border-radius: 5px; padding: 3px 6px; }
  button { cursor: pointer; background: var(--panel); }
  button:disabled { opacity: .45; cursor: default; }
  input[type=number] { width: 6.5em; }
  input.bad { outline: 2px solid var(--c-loss); }
  header { position: sticky; top: 0; z-index: 20; background: var(--bg); border-bottom: 1px solid var(--line); }
  nav { display: flex; gap: 4px; align-items: center; padding: 8px 16px; flex-wrap: wrap; max-width: 1400px; margin: 0 auto; }
  nav .brand { font-weight: 700; margin-right: 12px; color: var(--fg); }
  nav a[data-nav] { padding: 4px 10px; border-radius: 6px; color: var(--fg); }
  nav a.on { background: var(--panel); font-weight: 600; }
  #jump { margin-left: 12px; } #jumpIn { width: 260px; }
  #status { margin-left: auto; color: var(--muted); font-size: 13px; }
  .st-running { color: var(--accent); font-weight: 600; } .st-error { color: var(--c-loss); }
  #sim { max-width: 1400px; margin: 0 auto; padding: 4px 16px; }
  #sim summary { cursor: pointer; color: var(--muted); }
  #runOpts { display: flex; flex-wrap: wrap; gap: 8px 16px; align-items: center; margin: 8px 0; }
  #commands { font-size: 12px; max-height: 120px; overflow: auto; color: var(--muted); margin: 4px 0; }
  #errors { color: var(--c-loss); white-space: pre-wrap; font-size: 12px; }
  main { max-width: 1400px; margin: 0 auto; padding: 8px 16px 80px; }
  main.loading { opacity: .55; }
  .note { color: var(--muted); font-size: 12.5px; }
  .err { color: var(--c-loss); white-space: pre-wrap; }
  .empty { color: var(--muted); text-align: center; padding: 16px; } .empty.big { padding: 64px; font-size: 16px; }
  .right { margin-left: auto; }
  table.kv td { padding: 2px 16px 2px 0; vertical-align: top; }
  table.kv td:first-child { color: var(--muted); white-space: nowrap; }
  .chart { position: relative; height: 300px; margin-top: 8px; }
  .chart.short { height: 220px; } .chart.tall { height: 420px; }
  .cols2 { display: grid; grid-template-columns: 1fr 1fr; gap: 24px; }
  .cols3 { display: grid; grid-template-columns: 1fr 1fr 1fr; gap: 24px; }
  @media (max-width: 1000px) { .cols2, .cols3, .sides { grid-template-columns: 1fr !important; } }
  table.grid { border-collapse: collapse; width: 100%; font-size: 13px; }
  table.grid th, table.grid td { padding: 4px 8px; border-bottom: 1px solid var(--line); text-align: left; vertical-align: top; }
  table.grid th { position: sticky; top: 0; background: var(--bg); font-weight: 600; white-space: nowrap; z-index: 1; }
  th.sortable { cursor: pointer; user-select: none; } th.sortable:hover { color: var(--accent); }
  .num { text-align: right !important; font-variant-numeric: tabular-nums; white-space: nowrap; }
  tr.link { cursor: pointer; } tr.link:hover td { background: var(--panel); }
  td.build { max-width: 520px; }
  .tblwrap { max-height: 420px; overflow: auto; border: 1px solid var(--line); border-radius: 6px; }
  .tblwrap.big { max-height: 70vh; }
  .tblwrap.loading { opacity: .5; }
  .filters { display: flex; flex-wrap: wrap; gap: 8px 18px; align-items: center; padding: 10px 12px; background: var(--panel); border-radius: 8px; margin-bottom: 10px; }
  .filters .range input { width: 5.5em; }
  .tokens { display: flex; align-items: center; flex-wrap: wrap; gap: 4px; }
  .tokens input { width: 170px; }
  .chip button { border: 0; background: none; padding: 0 0 0 5px; color: inherit; line-height: 1; }
  .listbar { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; margin: 8px 0; font-size: 13px; }
  .listbar .right { display: flex; gap: 6px; align-items: center; flex-wrap: wrap; }
  .pager { display: flex; gap: 8px; align-items: center; margin: 8px 0; font-size: 13px; }
  .toolbar { display: flex; gap: 16px; align-items: center; flex-wrap: wrap; margin: 16px 0 4px; padding: 8px 12px; background: var(--panel); border-radius: 8px; }
  .chip { display: inline-block; padding: 0 7px; margin: 1px 3px 1px 0; border-radius: 10px; font-size: 12px; border: 1px solid; color: var(--fg); white-space: nowrap; line-height: 18px; }
  .chip:hover { text-decoration: none; filter: brightness(.95); }
  .chip.upgrades { border-color: #86b2e8; background: rgba(37,125,224,.10); }
  .chip.weapons { border-color: #efa77f; background: rgba(244,114,48,.12); }
  .chip.bug { border-color: #6cbf7b; background: rgba(0,138,23,.10); }
  .chip.new { box-shadow: inset 0 0 0 1.5px var(--accent); font-weight: 600; }
  .chip small { color: var(--muted); }
  .pips { display: inline-flex; gap: 2px; flex-wrap: wrap; vertical-align: middle; }
  .pip { width: 9px; height: 15px; border-radius: 2px; background: var(--c-tie); }
  .pip.W { background: var(--c-win); } .pip.L { background: var(--c-loss); }
  .pip:hover { outline: 2px solid var(--fg); }
  .badge { display: inline-block; font-size: 11px; font-weight: 600; padding: 0 6px; border-radius: 4px; color: #fff; background: var(--c-tie); text-transform: uppercase; line-height: 17px; }
  .badge.W { background: var(--c-win); } .badge.L { background: var(--c-loss); }
  .tW { color: var(--c-win); } .tL { color: var(--c-loss); }
  .delta { font-size: 12px; margin-left: 6px; white-space: nowrap; }
  .delta.up { color: var(--c-blue); } .delta.down { color: var(--c-orange); }
  ul.hl { list-style: none; padding: 0; margin: 0; } ul.hl li { margin: 3px 0; }
  .kpis { display: grid; grid-template-columns: repeat(auto-fill, minmax(210px, 1fr)); gap: 10px; margin: 12px 0 8px; }
  .kpi { background: var(--panel); border-radius: 8px; padding: 10px 12px; }
  .kpi a { color: inherit; display: block; } .kpi a:hover .t { color: var(--accent); }
  .kpi .t { color: var(--muted); font-size: 12px; } .kpi .v { font-size: 22px; font-weight: 650; } .kpi .v small { font-size: 13px; font-weight: 400; color: var(--muted); }
  .kpi .s { font-size: 12px; color: var(--muted); }
  .runhead { display: flex; gap: 12px; align-items: center; flex-wrap: wrap; }
  .runhead h2 { margin: 8px 4px; }
  .btn { display: inline-block; padding: 3px 10px; border: 1px solid var(--line); border-radius: 5px; background: var(--panel); color: var(--fg); }
  .btn.disabled { pointer-events: none; opacity: .35; }
  .battle { border: 1px solid var(--line); border-left: 4px solid var(--c-tie); border-radius: 8px; padding: 10px 12px; margin: 12px 0; scroll-margin-top: 60px; }
  .battle.W { border-left-color: var(--c-win); } .battle.L { border-left-color: var(--c-loss); }
  .battle.hl { background: var(--hl); }
  .only-W .battle:not(.W), .only-L .battle:not(.L), .only-T .battle:not(.T) { display: none; }
  .compact .vs { display: none; }
  .bhead { display: flex; gap: 14px; align-items: center; flex-wrap: wrap; margin-bottom: 8px; }
  .sides { display: grid; grid-template-columns: 1fr 1fr; gap: 12px; }
  .side { background: var(--panel); border-radius: 6px; padding: 8px 10px; border-left: 3px solid var(--c-blue); }
  .side.enemy { border-left-color: var(--c-orange); }
  .side .r { display: grid; grid-template-columns: 110px 1fr; gap: 8px; margin: 3px 0; }
  .vs { display: grid; grid-template-columns: 1fr minmax(120px, auto) 1fr; gap: 2px 10px; font-size: 12.5px; margin-top: 10px; }
  .vs .vh { color: var(--muted); font-size: 11px; text-align: center; } .vs .pvh { text-align: right; }
  .vs .pv, .vs .ev { position: relative; height: 18px; }
  .vs .bar { position: absolute; top: 2px; bottom: 2px; border-radius: 3px; }
  .vs .pv .bar { right: 0; background: rgba(37,125,224,.28); } .vs .ev .bar { left: 0; background: rgba(244,114,48,.28); }
  .vs .v { position: absolute; top: 0; font-variant-numeric: tabular-nums; } .vs .pv .v { right: 5px; } .vs .ev .v { left: 5px; }
  .vs .hi .v { font-weight: 700; }
  .vs .vk { text-align: center; color: var(--muted); }
  details pre { font-size: 12px; max-height: 400px; overflow: auto; background: var(--panel); padding: 8px; border-radius: 6px; }
</style>
</head>
<body>
<header>
  <nav>
    <a class="brand" href="#/">buggin stats</a>
    <a href="#/" data-nav="">Overview</a>
    <a href="#/runs" data-nav="runs">Runs</a>
    <a href="#/battles" data-nav="battles">Battles</a>
    <a href="#/items" data-nav="items">Items</a>
    <a href="#/stats" data-nav="stats">Stats</a>
    <form id="jump"><input id="jumpIn" list="jumpList" placeholder="Go to run #, item or stat…" autocomplete="off"></form>
    <span id="status"></span>
  </nav>
</header>
<details id="sim" open>
  <summary>Simulation</summary>
  <div id="runOpts">
    <label>Runs <input id="runs" type="number" value="1000" min="1"></label>
    <label>Processes <input id="processes" type="number" value="1" min="1"></label>
    <label>Base seed <input id="seed" type="number" value="1" min="0"></label>
    <label>Extra args <input id="extra" type="text" size="30"></label>
    <button id="run" type="button">Run</button>
    <button id="cancel" type="button" disabled>Cancel</button>
    <a href="/api/raw" download title="every run's raw battles; reload later with --load">Download all results (JSON)</a>
  </div>
  <p class="note">Executable <code id="exe"></code> in <code id="cwd"></code>. Process i runs with seed = base seed + i; same runs, processes and seed give the same results.</p>
  <pre id="commands"></pre>
  <pre id="errors" hidden></pre>
</details>
<main id="view"></main>
<datalist id="itemList"></datalist>
<datalist id="jumpList"></datalist>
<script>
const CFG = ${JSON.stringify({ WINS_TO_FINISH, TIMEOUT_S })};
(${client.toString()})();
</script>
</body>
</html>`;
