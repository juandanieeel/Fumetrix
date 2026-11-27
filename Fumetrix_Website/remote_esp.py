"""Device-initiated HTTPS transport for the single Fumetrix gateway."""
import re
import secrets
from threading import Condition
from time import monotonic

POLL_PATH = '/api/device/exchange'
REPORT_TTL = 20
COMMAND_TIMEOUT = 15
BACKGROUND_TIMEOUT = 5
HEX_TOKEN = re.compile(r'[0-9a-f]{64}')
COMMAND_ID = re.compile(r'[0-9a-f]{16}')


class RemoteEsp:
    def __init__(self, token, parse_status):
        if not isinstance(token, str) or not HEX_TOKEN.fullmatch(token):
            raise ValueError('Remote ESP token must be 64 lowercase hexadecimal characters.')
        self.token = 'Bearer ' + token
        self.parse_status = parse_status
        self.cv = Condition()
        self.report = None
        self.report_at = 0
        self.command = None
        self.background = None

    def authorized(self, header):
        return (len(header) == len(self.token) and header.isascii() and
                secrets.compare_digest(header, self.token))

    def exchange(self, report, ack_id=None, ack_code=None):
        self.parse_status(report)
        with self.cv:
            now = monotonic()
            self.report, self.report_at = report, now
            command = self.command
            if command is not None and now < command['deadline']:
                if command['handed_off']:
                    if (ack_id == command['id'] and command['result'] is None and
                            ack_code in (202, 400, 403, 409, 404)):
                        command['result'] = ack_code
                        self.cv.notify_all()
                    return None
                command['handed_off'] = True
                return command['id'] + '\n' + command['path'] + '\n' + command['key']
            background, self.background = self.background, None
            if background is not None and now < background[2]:
                command_id, path, _ = background
                return command_id + '\n' + path + '\n'
            return None

    def request_background(self, path, method='POST'):
        # These operations can be reconstructed from the next status report.
        # Keep only one offer and leave the interactive acknowledgement slot free.
        if method != 'POST' or not re.fullmatch(
                r'/(sd-read\?slot=[0-9]{1,4}|limits\?values=[0-9.,-]{1,40})', path):
            raise ValueError('Unsupported background ESP request.')
        with self.cv:
            now = monotonic()
            if (self.report is None or now - self.report_at > REPORT_TTL or
                    self.command is not None):
                return
            if self.background is None or now >= self.background[2]:
                self.background = secrets.token_hex(8), path, now + BACKGROUND_TIMEOUT

    def latest_status(self):
        with self.cv:
            return self.report, self.report_at

    def request(self, path, method='GET', headers=None):
        with self.cv:
            if self.report is None or monotonic() - self.report_at > REPORT_TTL:
                raise OSError('Remote ESP has not reported recently.')
            if path == '/status' and method == 'GET':
                return self.report
            if (method != 'POST' or len(path) > 128 or
                    not re.fullmatch(r'/[a-zA-Z0-9/?&=.,_-]+', path)):
                raise ValueError('Unsupported remote ESP request.')
            if self.command is not None:
                raise OSError('A remote request is already pending.')
            key = (headers or {}).get('X-Fumetrix-SD-Key', '')
            if key and not HEX_TOKEN.fullmatch(key):
                raise ValueError('Invalid SD reset key.')
            command = {
                'id': secrets.token_hex(8),
                'path': path,
                'key': key,
                'deadline': monotonic() + COMMAND_TIMEOUT,
                'handed_off': False,
                'result': None,
            }
            self.command = command
            self.background = None  # The bridge can schedule a fresh sync later.
            try:
                while command['result'] is None:
                    remaining = command['deadline'] - monotonic()
                    if remaining <= 0:
                        raise TimeoutError('Remote device acknowledgement timed out.')
                    self.cv.wait(remaining)
                if command['result'] != 202:
                    raise ValueError('The ESP rejected the command. Check the current device state.')
                return 'Request accepted by ESP.'
            finally:
                self.command = None


def install_exchange(app, remote):
    from flask import Response, request

    @app.post(POLL_PATH, endpoint='remote_esp_exchange')
    def exchange():
        if not remote.authorized(request.headers.get('Authorization', '')):
            return Response(status=401)
        if request.mimetype != 'text/plain':
            return Response(status=415)
        ack_id = request.headers.get('X-Fumetrix-Ack-Id')
        ack_code = request.headers.get('X-Fumetrix-Ack-Code')
        if ack_id is not None or ack_code is not None:
            if not COMMAND_ID.fullmatch(ack_id or '') or ack_code not in ('202', '400', '403', '409', '404'):
                return Response(status=400)
            ack_code = int(ack_code)
        try:
            report = request.get_data(cache=False).decode('utf-8')
            if not report or len(report) > 2048:
                return Response(status=400)
            command = remote.exchange(report, ack_id, ack_code)
        except (UnicodeError, ValueError):
            return Response(status=400)
        if command is None:
            return Response(status=204)
        return Response(command, status=200, content_type='text/plain; charset=us-ascii')
