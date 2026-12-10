import unittest
from run import parse_output, metric

class ParserTest(unittest.TestCase):
    def test_wrk(self):
        raw='''  Latency Distribution
     50%  800.00us
     95%    2.00ms
     99%    0.10s
  1000 requests in 2.00s, 1.00MB read
  Socket errors: connect 1, read 2, write 3, timeout 4
  Non-2xx or 3xx responses: 15
Requests/sec:    500.00
Transfer/sec:    512.00KB
'''
        r=parse_output(raw,'wrk');self.assertEqual(r['qps'],500);self.assertEqual(r['transfer_bytes_s'],524288)
        self.assertEqual((r['p50_ms'],r['p95_ms'],r['p99_ms']),(0.8,2,100))
        self.assertEqual((r['requests'],r['non_success'],r['transport_errors']),(1000,15,10))
    def test_ab(self):
        raw='''Complete requests:      100
Failed requests:        0
Requests per second:    50.00 [#/sec] (mean)
Transfer rate:          10.00 [Kbytes/sec] received
  50%      1
  95%      2
  99%      3
'''
        r=parse_output(raw,'ab');self.assertEqual(r['qps'],50);self.assertEqual(r['transfer_bytes_s'],10240);self.assertEqual(r['p99_ms'],3)
    def test_missing(self):
        self.assertIsNone(parse_output('failed','wrk')['qps']);self.assertIsNone(metric('','missing'))
    def test_metric(self):
        self.assertEqual(metric('gateway_requests_total 100\n','gateway_requests_total'),100)

if __name__=='__main__':unittest.main()
