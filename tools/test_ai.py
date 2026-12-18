import json
import unittest
from ai_bench import cases, parse


class TestBench(unittest.TestCase):
    def setUp(self):
        self.rows = [dict(split_mode='layer', devices='CUDA0/CUDA1', n_depth=0,
                          tensor_split='2.00/1.00', n_prompt=p, n_gen=n, avg_ts=rate)
                     for p,n,rate in [(512,0,240), (0,128,32)]]

    def read(self):
        return parse('\n'.join(map(json.dumps,self.rows)), 'layer', 'CUDA0/CUDA1', 0,'2/1')

    def test_order(self):
        plans = list(cases('CUDA1','CUDA0',['2/1']))
        self.assertEqual(len(plans),5)
        self.assertEqual(plans[0][2], 'CUDA1')
        self.assertEqual(plans[-1][2], 'CUDA1/CUDA0')

    def test_rates(self):
        self.assertEqual(self.read(), {'pp512':240, 'tg128':32})

    def test_fallback(self):
        self.rows[1]['split_mode']='none'
        self.assertRaises(ValueError,self.read)

    def test_wrong_split(self):
        self.rows[0]['tensor_split']='1/2'
        self.assertRaises(ValueError,self.read)

    def test_missing(self):
        self.rows.pop()
        self.assertRaises(ValueError,self.read)


if __name__=='__main__':
    unittest.main()
