"""Reference-first loss must detect brief speech damage and preserve level invariance."""
import unittest
import torch
from train_reference import local_preservation_error
from reference_evaluate import metrics
import numpy as np

class ReferenceLoss(unittest.TestCase):
    def setUp(self):
        self.x = torch.randn(2, 12000, generator=torch.Generator().manual_seed(71))*.03

    def test_identity_and_silence(self):
        self.assertLess(float(local_preservation_error(self.x,self.x)),1e-5)
        silence=torch.zeros_like(self.x,requires_grad=True)
        value=local_preservation_error(silence,silence)
        self.assertEqual(float(value.detach()),0)
        value.backward()
        self.assertTrue(torch.isfinite(silence.grad).all())

    def test_brief_damage_has_more_weight_than_crop_average(self):
        y=self.x.clone();y[:,4800:5760]*=.5;y.requires_grad_()
        local=local_preservation_error(y,self.x)
        average=((y-self.x).square().mean(-1)/self.x.square().mean(-1)).sqrt().mean()
        self.assertGreater(float(local.detach()),float(average.detach()))
        local.backward()
        self.assertTrue(torch.isfinite(y.grad).all())
        self.assertLess(float((y.grad[:,4800:5760]*self.x[:,4800:5760]).sum()),0)

    def test_quiet_speech_is_equally_protected(self):
        y=self.x*.9
        self.assertAlmostEqual(float(local_preservation_error(y,self.x)),
            float(local_preservation_error(y*.05,self.x*.05)),places=5)

class ReferenceMetrics(unittest.TestCase):
    def test_silencing_or_turning_down_speech_cannot_pass(self):
        x=np.random.default_rng(33).normal(0,.03,4800)
        self.assertTrue(metrics(x,x)['passed'])
        self.assertFalse(metrics(x*.8,x)['passed'])
        self.assertFalse(metrics(np.zeros_like(x),x)['passed'])
        self.assertFalse(metrics(-x,x)['passed'])

if __name__=='__main__':unittest.main()
