from pathlib import Path
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

ROOT=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(ROOT),str(ROOT/'.deps')]
from desktop_service import DesktopService, read_config, join_wifi


class DesktopTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.service=DesktopService(Path(self.temp.name)/'data.sqlite3')

    def tearDown(self):
        self.service.close()
        self.temp.cleanup()

    def wait_samples(self,pose):
        self.service.demo_pose=pose
        # Enough stable readings for the actual calibration endpoint.
        time.sleep(1.4)

    def test_full_demo_baseline_calibration_through_flask(self):
        self.service.connect('Demo')
        pid=self.service.call('profiles',{'name':'Desktop test'})['id']
        self.service.call(f'profiles/{pid}/calibration/start',{})
        self.wait_samples('straight')
        self.assertEqual(self.service.call('calibration/baseline',{})['baseline_raw'],[1400]*4)
        self.wait_samples('curl')
        self.service.call('calibration/curl',{})
        self.service.call('calibration/finish',{})
        live=self.service.call(f'live?profile_id={pid}')
        self.assertEqual(live['curl_percent'],[100]*4)
        self.assertEqual(live['angles_deg'],[None]*4)

    def test_disconnect_stops_worker_and_does_not_refresh_old_readings(self):
        self.service.connect('Demo')
        worker=self.service.worker
        time.sleep(.1)
        self.service.disconnect()
        self.assertFalse(worker.is_alive())
        time.sleep(.1)
        self.assertFalse(self.service.call('live')['connected'])

    def test_reconnect_does_not_leave_old_worker_running(self):
        self.service.connect('Demo')
        first=self.service.worker
        self.service.connect('Demo')
        self.assertFalse(first.is_alive())
        self.assertTrue(self.service.worker.is_alive())

    def test_invalid_wifi_configuration_does_not_start_worker(self):
        with self.assertRaises(ValueError): self.service.connect('Wi-Fi','http://bad/','short')
        self.assertIsNone(self.service.worker)

    def test_local_config_takes_precedence_without_rewriting_files(self):
        with tempfile.TemporaryDirectory() as folder, patch('desktop_service.ROOT',Path(folder)):
            location=Path(folder)/'firmware'/'RehabGlove'; location.mkdir(parents=True)
            (location/'config.example.h').write_text('const char *DEVICE_KEY = "example-not-a-real-key";')
            local='const char *DEVICE_KEY = "local-not-a-real-key";'
            (location/'config.h').write_text(local)
            self.assertEqual(read_config()['DEVICE_KEY'],'local-not-a-real-key')
            self.assertEqual((location/'config.h').read_text(),local)

    def test_wifi_failure_does_not_reveal_password(self):
        with patch('desktop_service.sys.platform','win32'), patch('desktop_service.subprocess.CREATE_NO_WINDOW',0,create=True), \
             patch('desktop_service.subprocess.run') as run:
            run.return_value.returncode=1
            with self.assertRaises(ValueError) as error: join_wifi('Test network','test-password')
            self.assertNotIn('test-password',str(error.exception))
