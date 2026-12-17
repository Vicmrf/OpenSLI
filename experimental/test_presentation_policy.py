import unittest
from presentation_policy import Frame, Scheduler

class PolicyTests(unittest.TestCase):
    def setUp(self):
        self.s = Scheduler(2)
    def warm(self):
        for _ in range(20):
            self.s.observe(1, 2, 1)
    def test_cold(self):
        self.assertFalse(self.s.admit(Frame(0, 100, 0), 0))
    def test_capacity(self):
        self.warm()
        self.assertTrue(self.s.admit(Frame(0, 20, 0), 0))
        self.assertTrue(self.s.admit(Frame(1, 20, 0), 0))
        self.assertFalse(self.s.admit(Frame(2, 20, 0), 0))
    def test_deadline(self):
        self.warm()
        self.assertFalse(self.s.admit(Frame(0, 4, 0), 0))
    def test_reset(self):
        self.warm()
        f = Frame(0, 20, 0)
        self.assertTrue(self.s.admit(f, 0))
        self.s.reset()
        self.assertFalse(self.s.complete(f, 1))
    def test_late(self):
        self.warm()
        f = Frame(0, 20, 0)
        self.assertTrue(self.s.admit(f, 0))
        self.assertFalse(self.s.complete(f, 21))
    def test_unsupported(self):
        self.warm()
        self.assertFalse(self.s.admit(Frame(0, 20, 0), 0, False))

if __name__ == "__main__":
    unittest.main()
