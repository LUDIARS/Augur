# 無作為な関数と契約を作り、証明の結果を全入力 (65,536 通り) の実行と突き合わせる
import json, os, random, re, subprocess, sys
seed, count, out = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
prove, flags = sys.argv[4], sys.argv[5:]
rnd = random.Random(seed)
def expr(d, names):
    if d == 0 or rnd.random() < .2: return rnd.choice(names + [f"K({rnd.choice([0,1,2,3,7,31,100,127,-1,-5,65536,2147483647])})"])
    k = rnd.random(); a, b = expr(d-1, names), expr(d-1, names)
    if k < .55: return f"({a} {rnd.choice(['+','-','*','+','-','/','%','&','|','^'])} {b})"
    if k < .62: return f"({a} {rnd.choice(['<<','>>'])} {b})"
    if k < .72: return f"({cond(d-1,names)} ? {a} : {b})"
    if k < .8: return f"static_cast<signed char>({a})"
    if k < .87: return f"static_cast<int>(static_cast<unsigned>({a}) {rnd.choice(['+','*','/','>>'])} 3U)"
    if k < .93: return f"(- {a})"
    return f"(~{a})"
def cond(d, names):
    c = f"{expr(max(d-1,0),names)} {rnd.choice(['<','<=','>','>=','==','!='])} {expr(max(d-1,0),names)}"
    return f"({c} {rnd.choice(['&&','||'])} {expr(0,names)} {rnd.choice(['<','!='])} {expr(1,names)})" if rnd.random() < .3 else f"({c})"
def body(i):
    n = ["a","b"]; s = [f"int v = {expr(2,n)};"]; n = n + ["v"]
    for _ in range(rnd.randint(0,2)):
        k = rnd.random()
        if k < .4: s.append(f"if {cond(2,n)} {{ v = {expr(2,n)}; }} else {{ {rnd.choice(['v += 1;', 'return '+expr(1,n)+';', '--v;'])} }}")
        elif k < .6: s.append(f"v {rnd.choice(['+=','-=','*=','^='])} {expr(1,n)};")
        elif k < .8 and i: s.append(f"v = CALL(f{rnd.randrange(i)})(static_cast<signed char>({expr(1,n)}), b);")
        else:
            inv = rnd.choice(["", f"LORICA_CONTRACT_ASSERT({cond(1,n+['i'])});", "LORICA_CONTRACT_ASSERT(0 <= i && i < 4);"])
            s.append(f"for (int i = 0; i < {rnd.randint(1,4)}; ++i) {{ {inv} v = {expr(1,n+['i'])}; {rnd.choice(['','if '+cond(1,n)+' break;','if '+cond(1,n)+' continue; v ^= 1;'])} }}")
    return " ".join(s + [f"return {expr(1,n)};"])
f, c = [], []
def post(i):
    return rnd.choice([f"r {rnd.choice(['<=','>=','!='])} {rnd.choice([-200,-1,0,100,128,40000])}", f"r == ({expr(1,['a','b'])}) || r <= 127", cond(1,["r","a","b"]), "r <= 2147483647", "r >= a || r < 128", "true"])
for i in range(count):
    f.append(f"int f{i}(signed char a, signed char b) {{ {body(i)} }}")
    pre = rnd.choice(["true", "a > 0", "a >= 0 && b > 0", "a <= b", "b != 0 && b > -100", "0 <= a && a < 20 && 0 < b && b < 20", cond(1,["a","b"])])
    c.append(f'inline constexpr auto f{i} = [](auto on) {{ return std::move(on).pre([](signed char a, signed char b) {{ return {pre}; }}, "pre").post([](int r, signed char a, signed char b) {{ return {post(i)}; }}, "post"); }};')
text = "#include <lorica/contract_overlay.hpp>\n#ifndef K\n#define K(n) n\n#define CALL(f) f\n#endif\n#include <utility>\nnamespace fz {\n" + "\n".join(f"int f{i}(signed char a, signed char b);" for i in range(count)) + "\nnamespace contract {\n" + "\n".join(c) + "\n}\n" + "\n".join(f) + "\n}\n"
open(out+".cpp","w").write(text)
assert 2 != subprocess.run([prove,"--scope","fz","--timeout","1500","--json",out+".json",out+".cpp","--","-w",*flags], stdout=subprocess.DEVNULL).returncode
report = {e["name"]: e for e in json.load(open(out+".json"))["functions"]}
main = f'''#include <lorica/contract_overlay.hpp>
static int k(int n) {{ volatile int v = n; return v; }}
#define K(n) k(n)
#define CALL(f) contract::f(LORICA_CONTRACT_WITH(observe, f))
#include "{out}.cpp"
#include <cstdio>
#include <csignal>
#include <csetjmp>
static sigjmp_buf back; static void trap(int) {{ siglongjmp(back, 1); }}
#include <lorica/contract_violation.hpp>
static bool bad; extern "C" void __ubsan_on_report() {{ bad = true; }}
static void broke(const lorica::contracts::contract_violation&) {{ bad = true; }}
template <class F, class C> void all(const char* name, F f, C c) {{ long wrong = 0, called = 0; const auto on = c(LORICA_CONTRACT(f));
 for (int a = -128; a < 128; ++a) for (int b = -128; b < 128; ++b) {{ bad = false; if (sigsetjmp(back, 1)) {{ ++called; ++wrong; continue; }} const auto r = on.test(static_cast<signed char>(a), static_cast<signed char>(b));
  if (r.status == lorica::contracts::test_status::precondition_failed && !bad) continue; ++called; if (bad || !r) ++wrong; }} std::printf("%s %ld %ld\\n", name, called, wrong); }}
int main() {{ std::signal(SIGFPE, trap); lorica::contracts::set_violation_handler(broke); ''' + " ".join(f'all("f{i}", fz::f{i}, fz::contract::f{i});' for i in range(count)) + "}\n"
open(out+"_run.cpp","w").write(main)
import glob
subprocess.run(["g++","-O0","-w","-fsanitize=undefined","-DLORICA_CONTRACT_EVALUATION_SEMANTIC=observe",*flags,out+"_run.cpp",*glob.glob(os.environ["LORICA"] + "/src/contract*.cpp"),"-o",out+"_run"], check=True)
truth = {l.split()[0]: tuple(map(int,l.split()[1:])) for l in subprocess.run([out+"_run"],capture_output=True,text=True,env={"UBSAN_OPTIONS":"print_stacktrace=0"}).stdout.splitlines()}
assert len(truth) == count, len(truth)
from collections import Counter
tally, wrong = Counter(), []
for name, (called, bad) in truth.items():
    state = report[name]["state"]; ub_pre = False; vac = any(x["kind"]=="vacuous" for x in report[name]["findings"])
    tally[(state, "正しい" if bad == 0 else "破れる")] += 1
    if state in ("証明済み",) and bad: wrong.append((name, state, called, bad))
    if state == "反例あり" and not bad and not vac: wrong.append((name, state, called, bad))
    if vac and called: wrong.append((name,"vacuous",called,bad))
print(seed, dict(tally), "食い違い", wrong)
sys.exit(bool(wrong))
