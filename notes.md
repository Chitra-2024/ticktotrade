ops: 1000000  (warmup 100000 not measured)
wall time: 0.185194 s   throughput: 5399748 ops/s
trades: 625306   traded qty: 15945817
latency ns   p50: 100   p99: 500   p99.9: 800   max: 1550400

ops: 1000000  (warmup 100000 not measured)
wall time: 0.182885 s   throughput: 5467922 ops/s
trades: 625306   traded qty: 15945817
latency ns   p50: 100   p99: 500   p99.9: 700   max: 2275600

ops: 1000000  (warmup 100000 not measured)
wall time: 0.186382 s   throughput: 5365313 ops/s
trades: 625306   traded qty: 15945817
latency ns   p50: 100   p99: 500   p99.9: 700   max: 2348200



== std::map book (baseline) ==
wall time: 0.225687 s   throughput: 4430909 ops/s
trades: 625306   traded qty: 15945817
latency ns   p50: 100   p99: 600   p99.9: 1600   max: 2139600

== flat array book (step 1) ==
wall time: 0.184838 s   throughput: 5410142 ops/s
trades: 625306   traded qty: 15945817
latency ns   p50: 100   p99: 500   p99.9: 1400   max: 2961900


== std::map book (baseline) ==
wall time: 0.186805 s   throughput: 5353170 ops/s
trades: 625306   traded qty: 15945817
latency ns   p50: 100   p99: 500   p99.9: 800   max: 1490600

== flat array book (step 1) ==
wall time: 0.181269 s   throughput: 5516672 ops/s
trades: 625306   traded qty: 15945817
latency ns   p50: 100   p99: 500   p99.9: 900   max: 1635000



== std::map book (baseline) ==
wall time: 0.188697 s   throughput: 5299509 ops/s
trades: 625306   traded qty: 15945817
latency ns   p50: 100   p99: 500   p99.9: 800   max: 2070500

== flat array book (step 1) ==
wall time: 0.161613 s   throughput: 6187601 ops/s
trades: 625306   traded qty: 15945817
latency ns   p50: 100   p99: 400   p99.9: 700   max: 1646500
