"""Regression checks for nonzero negative inputs and quiet speech targets."""
import unittest

import torch
from train import degrade


class TrainingExamples(unittest.TestCase):
    def test_noise_only_is_not_silent_or_an_identity_example(self):
        generator = torch.Generator().manual_seed(83)
        clean = torch.sin(torch.arange(12000)*.03)[None].repeat(12, 1)
        noisy, target = degrade(clean, generator, kinds=torch.full((12,), .3))
        self.assertEqual(torch.count_nonzero(target).item(), 0)
        self.assertTrue(torch.all(noisy.square().mean(-1) > 1e-8).item())

    def test_quiet_speech_is_preserved_as_a_clean_target(self):
        source = torch.sin(torch.arange(12000)*.03)[None].repeat(16, 1)*1e-3
        noisy, target = degrade(source, torch.Generator().manual_seed(8),
                                kinds=torch.zeros(16))
        torch.testing.assert_close(noisy, target, rtol=0, atol=0)
        rms = target.square().mean(-1).sqrt()
        self.assertTrue(torch.all(rms > .01).item())
        self.assertTrue(torch.any(rms < .03).item())
        self.assertTrue(torch.all(torch.nn.functional.cosine_similarity(source, target) > .99999).item())

    def test_speech_pause_keeps_noise_running(self):
        source = torch.sin(torch.arange(12000)*.03)[None].repeat(8, 1)
        noisy, target = degrade(source, torch.Generator().manual_seed(12),
                                kinds=torch.full((8,), .5))
        pause = target == 0
        self.assertGreater(pause.sum().item(), 1000)
        self.assertGreater(noisy[pause].square().mean().item(), 1e-8)


if __name__ == '__main__':
    torch.set_num_threads(4)
    unittest.main()
