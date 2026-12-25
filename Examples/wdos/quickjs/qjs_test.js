// QuickJS smoke test for wdos.
var failures = 0;
function check(name, cond) {
    if (!cond) {
        failures++;
        print("FAIL " + name);
    }
}

check("arith", 1 + 2 * 3 === 7 && (10 >> 1) === 5 && (2 ** 10) === 1024);
check("bigint", (2n ** 64n) === 18446744073709551616n && (10n / 3n) === 3n);
check("string", "abc".toUpperCase() === "ABC" && `x${1 + 2}` === "x3");
check("array", [1, 2, 3].map(x => x * 2).join(",") === "2,4,6");
check("sort", [3, 1, 2].sort((a, b) => a - b).join(",") === "1,2,3");

var obj = { a: 1, b: 2, sum() { return this.a + this.b; } };
check("object", obj.sum() === 3 && JSON.stringify(obj) === '{"a":1,"b":2}');
check("json", JSON.parse('{"x":[1,2,3]}').x[2] === 3);

class Base {
    constructor(x) { this.x = x; }
    get doubled() { return this.x * 2; }
    value() { return this.x; }
}
class Derived extends Base {
    constructor(x) { super(x + 1); }
    value() { return super.value() * 10; }
}
var d = new Derived(4);
check("class", d.value() === 50 && d.doubled === 10);

function makeCounter() {
    var n = 0;
    return function () { return ++n; };
}
var c = makeCounter();
check("closure", c() === 1 && c() === 2);

var sum = 0;
for (var i = 0; i < 100; i++) sum += i;
check("loop", sum === 4950);

function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
check("recursion", fib(15) === 610);

var caught = "";
try { throw new TypeError("bad"); } catch (e) { caught = e.name + ":" + e.message; }
check("exception", caught === "TypeError:bad");

check("regexp", /a+b/.test("aaab") && "abc123".replace(/\d+/, "#") === "abc#");
check("date", new Date(0).toISOString() === "1970-01-01T00:00:00.000Z");
check("math", Math.sqrt(81) === 9 && Math.max(1, 5, 3) === 5);

var m = new Map([["a", 1], ["b", 2]]);
var s = new Set([1, 2, 2, 3]);
check("mapset", m.get("b") === 2 && s.size === 3);

var ta = new Uint8Array([10, 20, 30]);
check("typedarray", ta.length === 3 && ta[1] === 20 && ta.reduce((a, b) => a + b, 0) === 60);

var proxy = new Proxy({ x: 5 }, { get(t, p) { return p === "x" ? t[p] + 1 : t[p]; } });
check("proxy", proxy.x === 6);

function* gen() { yield 1; yield 2; return 3; }
var g = gen();
check("generator", g.next().value === 1 && g.next().value === 2 && g.next().value === 3);

check("eval", eval("6 * 7") === 42 && new Function("a", "return a + 1")(41) === 42);

Promise.resolve(42).then(v => print("promise-ok " + v));

if (failures === 0)
    print("QJS_TESTS_DONE");
else
    print("QJS_TESTS_FAILED " + failures);
