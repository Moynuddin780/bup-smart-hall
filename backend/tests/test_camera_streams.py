"""Camera configuration: main / sub stream and the inference resolution of each camera."""
import sqlite3

import pytest

from conftest import Server, login

HIK = 'rtsp://admin:pw@192.168.68.101:554/Streaming/Channels/101'


def admin(server):
    c = server.client()
    login(c, 'male_admin1', 'male@2024')
    return c


def cfg(c, slot='gate_in'):
    return c.get('/cameras/api/config').get_json()['male'][slot]


@pytest.mark.parametrize('url, main, sub', [
    (HIK, HIK, HIK[:-3] + '102'),
    (HIK[:-3] + '102', HIK, HIK[:-3] + '102'),                                       # sub URL typed → main worked out
    ('rtsp://a:b@10.0.0.5/ISAPI/Streaming/channels/201', None, 'rtsp://a:b@10.0.0.5/ISAPI/Streaming/channels/202'),
    ('rtsp://admin:p@1.2.3.4:554/cam/realmonitor?channel=1&subtype=0', None,
     'rtsp://admin:p@1.2.3.4:554/cam/realmonitor?channel=1&subtype=1'),
    ('rtsp://admin:p@1.2.3.4:554/cam/realmonitor?channel=2', None,                  # Dahua without subtype
     'rtsp://admin:p@1.2.3.4:554/cam/realmonitor?channel=2&subtype=1'),
    ('rtsp://admin:p@192.168.68.105:554/media/video1', None, 'rtsp://admin:p@192.168.68.105:554/media/video2'),
    ('rtsp://admin:p@192.168.68.103:554/stream0', None, 'rtsp://admin:p@192.168.68.103:554/stream1'),
    ('rtsp://u:p@cam.local/stream1', None, 'rtsp://u:p@cam.local/stream2'),
    ('rtsp://u:p@10.1.1.9:554/h264Preview_01_main', None, 'rtsp://u:p@10.1.1.9:554/h264Preview_01_sub'),
    ('rtsp://u:p@10.1.1.9/h264/ch1/main/av_stream', None, 'rtsp://u:p@10.1.1.9/h264/ch1/sub/av_stream'),
    ('rtsp://u:p@10.1.1.9/unicast/c1/s0/live', None, 'rtsp://u:p@10.1.1.9/unicast/c1/s1/live'),
    ('rtsp://u:p@10.1.1.9:88/videoMain', None, 'rtsp://u:p@10.1.1.9:88/videoSub'),
    ('rtsp://u:p@10.1.1.9:554/11', None, 'rtsp://u:p@10.1.1.9:554/12'),
    ('rtsp://main:sub@10.1.1.9/live', None, ''),                                     # unknown brand (and no false hit in the password)
    ('', '', ''),
])
def test_sub_stream_url_is_worked_out(server, url, main, sub):
    r = admin(server).post('/cameras/api/streams', json={'url': url}).get_json()
    assert r['main_url'] == (url if main is None else main) and r['sub_auto'] == sub


def test_stream_and_resolution_are_saved(server):
    c = admin(server)
    assert c.post('/cameras/api/config', json={'male': {'gate_in': {
        'url': HIK, 'enabled': False, 'stream': 'sub', 'sub_url': '', 'resolution': '640×360'}}}).get_json()['status'] == 'ok'
    g = cfg(c)
    assert (g['stream'], g['resolution'], g['sub_url'], g['sub_auto']) == ('sub', '640x360', '', HIK[:-3] + '102')
    assert g['auto_width'] == 1280 and cfg(c, 'dining_1')['auto_width'] == 1920
    st = c.get('/gate/male/detections/in').get_json()
    assert st['configured_source'] == 'rtsp://admin:•••@192.168.68.101:554/Streaming/Channels/102'

    # a typed sub URL equal to the automatic one is not stored; bad resolutions mean "auto"
    c.post('/cameras/api/config', json={'male': {'gate_in': {'url': HIK, 'stream': 'sub', 'sub_url': HIK[:-3] + '102',
                                                             'resolution': 'huge'}}})
    g = cfg(c)
    assert g['sub_url'] == '' and g['resolution'] == ''

    # switching stream without a resolution resets it (a resolution belongs to its stream)
    c.post('/cameras/api/config', json={'male': {'gate_in': {'url': HIK, 'stream': 'sub', 'resolution': '704x576'}}})
    c.post('/cameras/api/config', json={'male': {'gate_in': {'url': HIK, 'stream': 'main'}}})
    g = cfg(c)
    assert g['stream'] == 'main' and g['resolution'] == ''
    assert c.get('/gate/male/detections/in').get_json()['configured_source'].endswith('/Channels/101')


def test_sub_stream_of_unknown_camera_must_be_typed(server):
    c = admin(server)
    url = 'rtsp://u:p@10.1.1.9/live'
    r = c.post('/cameras/api/config', json={'male': {'gate_out': {'url': url, 'stream': 'sub', 'sub_url': ''},
                                                     'gate_in': {'url': HIK}}})
    assert r.status_code == 400 and 'sub-stream URL' in r.get_json()['msg'] and 'Gate – Exit' in r.get_json()['msg']
    assert cfg(c, 'gate_out')['url'] == '' and cfg(c)['url'] == ''                 # nothing saved
    r = c.post('/cameras/api/config', json={'male': {'gate_out': {'url': url, 'stream': 'sub', 'sub_url': 'rtsp://u:p@10.1.1.9/live2'}}})
    assert r.get_json()['status'] == 'ok'
    g = cfg(c, 'gate_out')
    assert g['stream'] == 'sub' and g['sub_url'] == 'rtsp://u:p@10.1.1.9/live2'
    assert c.get('/gate/male/detections/out').get_json()['configured_source'] == 'rtsp://u:•••@10.1.1.9/live2'
    r = c.post('/cameras/api/test', json={'url': url, 'stream': 'sub'}).get_json()
    assert r['ok'] is False and 'sub-stream URL' in r['msg']


def test_older_clients_keep_running_the_typed_url(server):
    c = admin(server)
    c.post('/cameras/api/config', json={'male': {'dining_2': HIK[:-3] + '102'}})    # just the URL
    g = cfg(c, 'dining_2')
    assert g['stream'] == 'sub' and g['enabled'] is True
    assert c.get('/cameras/dining/male/dining_2/status').get_json()['configured_source'].endswith('/Channels/102')


def test_test_button_reports_the_chosen_stream(server):
    c = admin(server)
    r = c.post('/cameras/api/test', json={'url': 'rtsp://user:pw@127.0.0.1:9/Streaming/Channels/101', 'stream': 'sub'}).get_json()
    assert r['ok'] is False and 'refused' in r['msg']
    assert r['stream'] == 'sub' and r['source'] == 'rtsp://user:•••@127.0.0.1:9/Streaming/Channels/102'


def test_old_database_keeps_its_sub_stream(tmp_path):
    db = sqlite3.connect(tmp_path / 'test.db')
    db.execute('CREATE TABLE camera_configs (id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, slot VARCHAR(20) NOT NULL, '
               'url VARCHAR(500), label VARCHAR(60), enabled BOOLEAN NOT NULL, PRIMARY KEY (id), '
               'CONSTRAINT uq_camera_hall_slot UNIQUE (hall, slot))')
    db.execute("INSERT INTO camera_configs (hall, slot, url, label, enabled) VALUES ('male', 'gate_in', ?, 'Entry gate', 0)",
               (HIK[:-3] + '102',))
    db.execute("INSERT INTO camera_configs (hall, slot, url, label, enabled) VALUES ('male', 'gate_out', ?, 'Exit gate', 0)", (HIK,))
    db.commit()
    db.close()
    s = Server(tmp_path)
    try:
        rows = {r['slot']: r for r in s.sql("SELECT slot, stream, resolution FROM camera_configs WHERE hall = 'male'")}
        assert rows['gate_in']['stream'] == 'sub' and rows['gate_out']['stream'] == 'main'
        assert rows['gate_in']['resolution'] is None and rows['dining_1']['stream'] == 'main'
    finally:
        s.stop()


def test_config_page_shows_stream_and_resolution_controls(server):
    page = admin(server).get('/cameras/').text
    assert 'name="st-male-gate_in" value="main" checked' in page and 'id="res-male-gate_in"' in page
    assert 'id="sub-male-dining_4"' in page


def test_gate_entry_and_exit_on_one_camera_are_refused(server):
    """One stream for both gate directions would log every student IN and OUT in turn — refused with a clear error."""
    c = admin(server)
    assert server.client().post('/__test__/camera-source', json={'script': [{'repeat': 5}]}).get_json()['ok']
    c.post('/cameras/api/config', json={'male': {'gate_in': {'url': HIK, 'enabled': False, 'stream': 'main'},
                                                 'gate_out': {'url': HIK, 'enabled': False, 'stream': 'main'}}})
    c.post('/gate/male/start/in')
    st = c.get('/gate/male/detections/in').get_json()
    assert st['state'] == 'error' and 'same camera' in st['error']
    assert server.client().get('/__test__/camera-source').get_json() is None  # the camera was never opened
    # its sub-stream is still the same camera
    c.post('/cameras/api/config', json={'male': {'gate_out': {'url': HIK, 'enabled': False, 'stream': 'sub'}}})
    c.post('/gate/male/start/in')
    assert 'same camera' in (c.get('/gate/male/detections/in').get_json()['error'] or '')
    # another camera for the exit: fine
    c.post('/cameras/api/config', json={'male': {'gate_out': {'url': HIK.replace('.101', '.102'), 'enabled': False}}})
    assert c.post('/gate/male/start/in').get_json()['status'] == 'started'
    assert c.get('/gate/male/detections/in').get_json()['state'] != 'error'
    c.post('/gate/male/stop/in')
