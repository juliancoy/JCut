"""Validate the preservation objective against known waveform attenuation."""
import os
from pathlib import Path
import unittest
import torch
from model import LoiaconoTransform, SpeechRestorer
from train_preserving import preservation_loss

class PreservationObjective(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('LOIACONO_TEST_BASIS'):
            raise unittest.SkipTest('Set LOIACONO_TEST_BASIS to a validated external Loiacono bank')
        torch.set_num_threads(4)
        cls.transform=LoiaconoTransform(Path(os.environ['LOIACONO_TEST_BASIS']))
        generator=torch.Generator().manual_seed(19)
        cls.audio=torch.randn(2,12000,generator=generator)*.05

    def test_identity_bank_does_not_penalize_clean_audio(self):
        model=SpeechRestorer(version=3)
        loss,error,output=preservation_loss(model,self.audio,self.transform)
        self.assertLess(float(error.max()),1e-4)
        self.assertLess(float(loss),1e-4)
        torch.testing.assert_close(output,self.audio,rtol=0,atol=1e-5)

    def test_uniform_attenuation_is_penalized_equally_at_quiet_level(self):
        model=SpeechRestorer(version=3)
        torch.nn.init.constant_(model.convs[-1].bias,float(torch.log(torch.tensor(.8))))
        loud_loss,loud_error,_=preservation_loss(model,self.audio,self.transform)
        quiet_loss,quiet_error,_=preservation_loss(model,self.audio*.05,self.transform)
        torch.testing.assert_close(loud_error,torch.full((2,),.2),atol=1e-4,rtol=0)
        torch.testing.assert_close(quiet_error,loud_error,atol=1e-4,rtol=0)
        self.assertAlmostEqual(float(loud_loss),float(quiet_loss),places=4)
        loud_loss.backward()
        self.assertLess(float(model.convs[-1].bias.grad),0)
        self.assertTrue(all(p.grad is None or torch.isfinite(p.grad).all() for p in model.parameters()))

if __name__=='__main__':unittest.main()
