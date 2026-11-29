import importlib.util
import json
from pathlib import Path
import tempfile
import threading
import urllib.error
import urllib.request
from http.server import ThreadingHTTPServer
import unittest

spec = importlib.util.spec_from_file_location('applause_review_server', Path(__file__).resolve().parents[1]/'scripts/applause_review/server.py')
review = importlib.util.module_from_spec(spec)
spec.loader.exec_module(review)


class ReviewTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)
        alignment = self.root/'alignment'
        alignment.mkdir()
        self.media = self.root/'audio.wav'
        self.media.write_bytes(bytes(range(256))*8)
        (alignment/'applause-restoration.json').write_text(json.dumps({'frames':160000,'sample_rate':16000,'output':str(self.media),'applause_track':str(self.media),'intervals':[]}))
        (alignment/'jcut-alignment-validated.json').write_text('{"segments":[]}')
        self.state = review.ReviewState(self.root)
        self.server = ThreadingHTTPServer(('127.0.0.1',0),review.handler_for(self.state))
        self.thread = threading.Thread(target=self.server.serve_forever,daemon=True)
        self.thread.start()
        self.url = f'http://127.0.0.1:{self.server.server_port}'

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()
        self.temporary.cleanup()

    def request(self,path,**options):
        request=urllib.request.Request(self.url+path,**options)
        try:return urllib.request.urlopen(request)
        except urllib.error.HTTPError as error:return error

    def test_audio_seek_and_suffix_ranges(self):
        with self.request('/media/restored',headers={'Range':'bytes=900-999'}) as response:
            self.assertEqual(response.status,206)
            self.assertEqual(response.headers['Content-Range'],'bytes 900-999/2048')
            self.assertEqual(response.read(),self.media.read_bytes()[900:1000])
        with self.request('/media/restored',headers={'Range':'bytes=-32'}) as response:
            self.assertEqual(response.read(),self.media.read_bytes()[-32:])
        with self.request('/media/restored',headers={'Range':'bytes=10000-'}) as response:
            self.assertEqual(response.status,416)
            self.assertEqual(response.headers['Content-Range'],'bytes */2048')
        with self.request('/media/restored',method='HEAD') as response:
            self.assertEqual(response.headers['Content-Length'],'2048')
            self.assertEqual(response.read(),b'')

    def test_persistent_user_annotations_and_conflicting_writes(self):
        base=self.state.selections()['revision']
        value={'revision':base,'intervals':[{'id':'user-1','start':1,'end':3,'label':'Applause'}]}
        with self.request('/api/selections',method='POST',headers={'Content-Type':'application/json'},data=json.dumps(value).encode()) as response:
            self.assertEqual(response.status,200)
        restored=review.ReviewState(self.root).selections()
        self.assertEqual(restored['intervals'],value['intervals'])
        with self.request('/api/selections',method='POST',headers={'Content-Type':'application/json'},data=json.dumps(value).encode()) as response:
            self.assertEqual(response.status,409)
        self.assertEqual(self.state.selections(),restored)

    def test_invalid_annotations_and_cross_origin_writes(self):
        for interval in [{'id':'x','start':4,'end':2},{'id':'x','start':0,'end':11},{'id':'x','start':float('nan'),'end':2}]:
            value={'revision':self.state.selections()['revision'],'intervals':[interval]}
            with self.request('/api/selections',method='POST',headers={'Content-Type':'application/json'},data=json.dumps(value).encode()) as response:
                self.assertEqual(response.status,400)
        value={'revision':self.state.selections()['revision'],'intervals':[]}
        with self.request('/api/selections',method='POST',headers={'Content-Type':'application/json','Origin':'http://different-origin.invalid'},data=json.dumps(value).encode()) as response:
            self.assertEqual(response.status,403)
        self.assertFalse(self.state.selection_path.exists())

    def test_laughter_candidates_map_independently_and_keep_their_type(self):
        root=self.root/'alignment'
        (root/'jcut-alignment-validated.json').write_text(json.dumps({'segments':[{'slope':1,'offset_seconds':2,'reliable_reference_start_seconds':1,'reliable_reference_end_seconds':8,'knots':[{'reference_seconds':1,'candidate_seconds':3},{'reference_seconds':8,'candidate_seconds':10}]}]}))
        (root/'applause-refined-scores.json').write_text('[]')
        (root/'review-waveform.json').write_text('{"peaks":[],"hop_seconds":0.25}')
        (root/'laughter-intervals.json').write_text('{"intervals":[]}')
        (root/'laughter-refined-scores.json').write_text('[{"video_seconds":4,"confidence":0.23}]')
        (root/'laughter-candidates.json').write_text(json.dumps({'intervals':[{'video_start_seconds':4,'video_end_seconds':5,'peak_confidence':.23,'tentative':True},{'video_start_seconds':20,'video_end_seconds':21,'peak_confidence':.2,'tentative':True}]}))
        data=self.state.data()
        self.assertEqual(len(data['detected']),1)
        event=data['detected'][0]
        self.assertEqual((event['label'],event['start'],event['end'],event['tentative']),('Laughter',2,3,True))
        self.assertEqual(data['laughter_scores'],[[2,.23]])
        value={'revision':self.state.selections()['revision'],'intervals':[{'id':'laughter','start':2,'end':3,'label':'Laughter'}]}
        self.assertEqual(self.state.save(value)['intervals'][0]['label'],'Laughter')

    def test_arbitrary_paths_are_not_served(self):
        with self.request('/media/../../etc/passwd') as response:
            self.assertEqual(response.status,404)

if __name__=='__main__':unittest.main()
