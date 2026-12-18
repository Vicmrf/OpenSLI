import csv
import io
import json
import unittest
import bench


def synthetic():
    rows = [bench.HEADER[:]]
    for n, picture in enumerate(bench.STEPS, 1):
        ms = 25 if n == 20 else 10 if n == 2 else 20
        rows.append([n, 'test setting, synthetic', picture, round(1000/ms, 2),
                     ms, 42, 9, 3, 2, 2, 1, .5, .5, 8192, 'private, map', '777 888 999'])
    return rows


def encode(rows):
    f = io.StringIO(newline='')
    csv.writer(f).writerows(rows)
    return f.getvalue().encode('utf-8-sig')


class Tests(unittest.TestCase):
    def test_summary(self):
        d = bench.analyze(encode(synthetic()))
        self.assertEqual(d['baseline_drift_percent'], 25)
        self.assertEqual(d['steps'][1]['delta_vs_start_ms'], 10)
        self.assertEqual(d['steps'][1]['delta_vs_end_ms'], 15)
        self.assertFalse(d['eligible_for_admission'])
        for private in ('777 888', 'private', 'test setting', 'p95'):
            self.assertNotIn(private, json.dumps(d))

    def test_schema(self):
        for r in ([], synthetic()[:-1], synthetic() + [synthetic()[1]]):
            with self.assertRaises(ValueError):
                bench.analyze(encode(r))
        for line, col, val in [(0,1,'unknown'), (2,0,'1'), (3,2,'alien'), (1,4,'0'),
                               (4,5,'NaN'), (6,9,'Inf'), (10,10,-1), (12,3,22), (13,13,0.5)]:
            r = synthetic()
            r[line][col] = val
            with self.subTest(line=line, col=col), self.assertRaises(ValueError):
                bench.analyze(encode(r))

    def test_bounds(self):
        for raw in [b'x'*(bench.LIMIT+1), b'\0', b'\xff', b'"bad']:
            with self.assertRaises((ValueError, csv.Error)):
                bench.analyze(raw)


if __name__ == '__main__':
    unittest.main()
