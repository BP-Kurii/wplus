"""Generates the test files in assets-test/ that cannot be written by hand.

    python -I tools/testassets/generate_test_assets.py              # small samples only
    python -I tools/testassets/generate_test_assets.py --large      # plus the large files
    python -I tools/testassets/generate_test_assets.py --large --log-gb 5 --json-gb 2

Small samples (assets-test/samples/...): encodings, line endings, control
characters, invalid bytes, binary files, a long line. They are deterministic,
small, and kept in the project.

Large files (assets-test/large/, never committed, see .gitignore):
  huge.log             log lines (default 5 GiB), with ERROR/WARN lines at known intervals
  huge.json            one JSON array of objects, one object per line (default 2 GiB)
  long-line.json       minified JSON on a single line (default 64 MiB)
  manifest.json        sizes, line counts and markers the tests check against

Existing large files are kept if their size matches the manifest; --force rewrites them.
"""

import argparse
import json
import os
import random
import struct
import sys
import zlib

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'assets-test'))
SAMPLES = os.path.join(ROOT, 'samples')
LARGE = os.path.join(ROOT, 'large')
GIB = 1024 ** 3
MIB = 1024 ** 2


def write(relative, data):
    path = os.path.join(SAMPLES, relative)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def png(width, height):
    def chunk(kind, payload):
        body = kind + payload
        return struct.pack('>I', len(payload)) + body + struct.pack('>I', zlib.crc32(body) & 0xFFFFFFFF)
    raw = b''
    for y in range(height):
        raw += b'\x00' + b''.join(bytes((x * 255 // width, y * 255 // height, 160)) for x in range(width))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


def small_samples():
    text = 'Grüße aus Köln: Äpfel, Öfen, Übermut, Straße.\nZweite Zeile mit € und „Anführungszeichen“.\n'
    write('text/utf8-bom.txt', b'\xef\xbb\xbf' + text.encode('utf-8'))
    write('text/utf16le-bom.txt', b'\xff\xfe' + text.encode('utf-16-le'))
    write('text/utf16be-bom.txt', b'\xfe\xff' + text.encode('utf-16-be'))
    write('text/utf16le-nobom.txt', ('Plain ASCII text in UTF-16 without a byte order mark.\n' * 4).encode('utf-16-le'))
    write('text/windows1252.txt', 'Grüße aus Köln, 5 € für Äpfel – „alt“ und ‰.\nZeile zwei: ß.\n'.encode('cp1252'))
    write('text/crlf.txt', b'first line\r\nsecond line\r\nthird line\r\n')
    write('text/mixed-line-endings.txt', b'unix\nwindows\r\nold mac\rlast\n')
    write('text/classic-mac.txt', b'first\rsecond\rlast\r')  # CR only
    write('text/no-final-newline.txt', b'line one\nline two without newline')
    write('text/control-chars.txt', b'NUL:\x00 SOH:\x01 BEL:\x07 ESC:\x1b DEL:\x7f end\nsecond \x00\x00 line\n')
    write('text/invalid-utf8.txt', b'valid \xc3\xa4 then invalid \xe4 and \xff\xfe and a cut \xe2\x82\nnext line\n')
    write('text/long-line.txt', (b'0123456789abcdef' * (2 * MIB // 16)) + b'\n')  # 2 MiB on one line
    write('json/crlf-pretty.json', b'{\r\n  "a": [\r\n    1,\r\n    2\r\n  ],\r\n  "b": {}\r\n}\r\n')
    # UTF-16 JSON whose raw bytes contain '{', '[' and '}' inside CJK characters:
    # U+7B7B is 7B 7B ("{{") in UTF-16LE, U+5B5B is "[[", U+7D7D is "}}".
    cjk = '{\n  "' + chr(0x7B7B) + '": [\n    "' + chr(0x5B5B) + chr(0x7D7D) + '",\n    "ok"\n  ]\n}\n'
    write('json/utf16le-brace-bytes.json', b'\xff\xfe' + cjk.encode('utf-16-le'))
    write('json/utf8-bom.json', b'\xef\xbb\xbf{"bom": true, "text": "\xc3\xa4"}\n')
    rng = random.Random(4711)
    items = ','.join('{"id":%d,"name":"item %d","value":%d.%d,"ok":%s}'
                     % (i, i, rng.randrange(1000), rng.randrange(10), 'true' if i % 3 else 'false')
                     for i in range(14000))
    write('json/minified-1mb.json', ('{"items":[' + items + ']}').encode('ascii'))
    write('binary/random.bin', bytes(rng.randrange(256) for _ in range(64 * 1024)))
    write('binary/nul-heavy.dat', (b'\x00' * 1000 + b'TEXT' + b'\x00' * 1000) * 8)
    write('binary/gradient.png', png(32, 16))
    log_samples()
    print('samples written to', SAMPLES)


# ---------------------------------------------------------------- log samples
# Deterministic: the number of entries of each kind is fixed (tst_logscan checks them); only the
# variable parts (ids, addresses, durations, order) come from the seeded random generator.

LOG_SERVICES_COUNTS = {
    # kind: (level, count)
    'request': ('INFO', 120), 'login': ('INFO', 40), 'cache': ('INFO', 25), 'job': ('INFO', 15),
    'sql': ('DEBUG', 60),
    'slow': ('WARN', 30), 'retry': ('WARN', 20),
    'refused': ('ERROR', 24), 'npe': ('ERROR', 10), 'query': ('ERROR', 6), 'payment': ('ERROR', 4),
    'body': ('ERROR', 2), 'oom': ('FATAL', 1),
}


def services_log():
    """A Java service log (Logback style): levels, repeated errors with variable parts, stack
    traces (indented), SQL over several lines (not indented: only the time stamp rule joins
    them), long JSON payloads and two very long lines."""
    rng = random.Random(1117)
    kinds = [kind for kind, (_, count) in LOG_SERVICES_COUNTS.items() for _ in range(count)]
    rng.shuffle(kinds)
    hosts = ['inventory', 'billing', 'search', 'mailer']
    users = ['alice', 'bob', 'carol', 'dave', 'erin', 'frank', 'grace', 'heidi']
    threads = ['main', 'http-nio-8080-exec-1', 'http-nio-8080-exec-2', 'http-nio-8080-exec-7', 'scheduler-1', 'worker-3']
    ms = 0
    out = []

    def ip():
        return '10.%d.%d.%d' % (rng.randrange(256), rng.randrange(256), rng.randrange(1, 255))

    def uuid():
        return '%08x-%04x-4%03x-%04x-%012x' % (rng.getrandbits(32), rng.getrandbits(16), rng.getrandbits(12),
                                                0x8000 | rng.getrandbits(14), rng.getrandbits(48))

    for kind in kinds:
        ms += rng.randrange(5, 4000)
        stamp = '2026-11-17 %02d:%02d:%02d.%03d' % (8 + ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)
        level = LOG_SERVICES_COUNTS[kind][0]
        head = '%s %-5s [%s] ' % (stamp, level, rng.choice(threads))
        if kind == 'request':
            path = rng.choice(['/api/users/%d' % rng.randrange(1, 9999), '/api/orders/%d' % rng.randrange(1, 99999),
                               '/api/products?page=%d' % rng.randrange(1, 40)])
            out.append(head + 'c.e.shop.web.RequestLog - %s %s handled in %d ms' % (rng.choice(['GET', 'POST']), path, rng.randrange(3, 400)))
        elif kind == 'login':
            out.append(head + 'c.e.shop.auth.LoginService - User %s logged in from %s' % (rng.choice(users), ip()))
        elif kind == 'cache':
            out.append(head + 'c.e.shop.cache.CatalogCache - Cache refreshed (%d entries)' % rng.randrange(100, 50000))
        elif kind == 'job':
            out.append(head + 'c.e.shop.jobs.Cleanup - Scheduled job cleanup finished in %d ms, %d rows removed'
                       % (rng.randrange(10, 9000), rng.randrange(0, 500)))
        elif kind == 'sql':
            out.append(head + 'org.hibernate.SQL - select o.id, o.total from orders o where o.customer_id=%d' % rng.randrange(1, 5000))
        elif kind == 'slow':
            out.append(head + 'c.e.shop.client.HttpClient - Slow response from %s (%d ms)' % (rng.choice(hosts), rng.randrange(1500, 9000)))
        elif kind == 'retry':
            out.append(head + 'c.e.shop.client.HttpClient - Retrying request %s (attempt %d/3)' % (uuid(), rng.randrange(1, 4)))
        elif kind == 'refused':
            out.append(head + 'c.e.shop.client.HttpClient - Connection refused while calling http://%s:%d/api'
                       % (rng.choice(hosts), rng.choice([8080, 9000, 9443])))
        elif kind == 'npe':
            out.append(head + 'c.e.shop.web.ErrorHandler - Request %s failed' % uuid())
            out.append('java.lang.NullPointerException: Cannot invoke "Customer.getAddress()" because "customer" is null')
            out.append('\tat com.example.shop.orders.OrderService.ship(OrderService.java:%d)' % rng.randrange(40, 400))
            out.append('\tat com.example.shop.orders.OrderController.ship(OrderController.java:58)')
            out.append('\tat java.base/jdk.internal.reflect.DirectMethodHandleAccessor.invoke(DirectMethodHandleAccessor.java:103)')
            out.append('\tat org.springframework.web.method.support.InvocableHandlerMethod.doInvoke(InvocableHandlerMethod.java:255)')
            out.append('Caused by: java.lang.IllegalStateException: customer %d not loaded' % rng.randrange(1, 5000))
            out.append('\tat com.example.shop.customers.CustomerRepository.find(CustomerRepository.java:31)')
            out.append('\t... 42 more')
        elif kind == 'query':
            out.append(head + 'c.e.shop.reports.SalesReport - Query failed: deadlock detected, statement was:')
            out.append('SELECT c.name, SUM(o.total) AS revenue')
            out.append('FROM orders o JOIN customers c ON c.id = o.customer_id')
            out.append("WHERE o.created_at >= '2026-11-%02d'" % rng.randrange(1, 17))
            out.append('GROUP BY c.name ORDER BY revenue DESC;')
        elif kind == 'payment':
            items = ','.join('{"sku":"SKU-%05d","name":"%s","qty":%d,"price":%d.%02d}'
                             % (rng.randrange(99999), rng.choice(['Lamp', 'Desk', 'Chair', 'Shelf', 'Cable']), rng.randrange(1, 9),
                                rng.randrange(1, 900), rng.randrange(100)) for _ in range(60))
            out.append(head + 'c.e.shop.payments.Gateway - Payment rejected for order %d: payload={"order":%d,"items":[%s],"currency":"EUR"}'
                       % (rng.randrange(1, 99999), rng.randrange(1, 99999), items))
        elif kind == 'body':
            blob = ''.join(rng.choice('ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/') for _ in range(40000))
            out.append(head + 'c.e.shop.web.UploadController - Request body too large (40000 bytes), first part: ' + blob)
        elif kind == 'oom':
            out.append(head + 'c.e.shop.Application - Out of memory, shutting down')
            out.append('java.lang.OutOfMemoryError: Java heap space')
            out.append('\tat java.base/java.util.Arrays.copyOf(Arrays.java:3537)')
    return '\n'.join(out) + '\n'


LOG_PYTHON_COUNTS = {'info': 70, 'debug': 20, 'warning': 15, 'error': 10, 'traceback': 5, 'critical': 1}


def python_log():
    """Python logging ("%(asctime)s - %(name)s - %(levelname)s - %(message)s") with tracebacks of
    logger.exception and lines of the warnings module."""
    rng = random.Random(2026)
    kinds = [kind for kind, count in LOG_PYTHON_COUNTS.items() for _ in range(count)]
    rng.shuffle(kinds)
    out = []
    seconds = 0
    for kind in kinds:
        seconds += rng.randrange(1, 90)
        stamp = '2026-11-17 %02d:%02d:%02d,%03d' % (9 + seconds // 3600, seconds // 60 % 60, seconds % 60, rng.randrange(1000))
        if kind == 'info':
            out.append('%s - app.api - INFO - %s "%s /items/%d HTTP/1.1" 200' % (stamp, '127.0.0.1', rng.choice(['GET', 'PUT']), rng.randrange(1, 500)))
        elif kind == 'debug':
            out.append('%s - app.db - DEBUG - Query took %d ms' % (stamp, rng.randrange(1, 80)))
        elif kind == 'warning':
            out.append('%s - app.payments - WARNING - Exchange rate for %s is %d minutes old'
                       % (stamp, rng.choice(['USD', 'CHF', 'GBP']), rng.randrange(10, 120)))
        elif kind == 'error':
            out.append('%s - app.mail - ERROR - Could not send mail to %s@example.com: timeout after %d s'
                       % (stamp, rng.choice(['anna', 'ben', 'cleo']), rng.randrange(5, 60)))
        elif kind == 'traceback':
            out.append('%s - app.worker - ERROR - Task import_prices failed' % stamp)
            out.append('Traceback (most recent call last):')
            out.append('  File "/srv/app/worker.py", line %d, in run' % rng.randrange(20, 200))
            out.append('    result = task()')
            out.append('  File "/srv/app/prices.py", line 48, in import_prices')
            out.append('    value = int(row["price"])')
            out.append("ValueError: invalid literal for int() with base 10: '%d,%02d'" % (rng.randrange(1, 99), rng.randrange(100)))
        elif kind == 'critical':
            out.append('%s - app - CRITICAL - Database unreachable, stopping' % stamp)
    # The warnings module writes without a time stamp (to stderr, which is often the same file).
    out.insert(10, '/srv/app/prices.py:12: DeprecationWarning: datetime.datetime.utcnow() is deprecated')
    out.insert(11, '  now = datetime.datetime.utcnow()')
    return '\n'.join(out) + '\n'


LOG_PHP_COUNTS = {'notice': 30, 'warning': 25, 'deprecated': 10, 'fatal': 6, 'parse': 2}


def php_error_log():
    """PHP's error_log: notices, warnings, deprecations, uncaught exceptions with a stack trace over
    several lines (without time stamps) and parse errors."""
    rng = random.Random(1999)
    kinds = [kind for kind, count in LOG_PHP_COUNTS.items() for _ in range(count)]
    rng.shuffle(kinds)
    files = ['/var/www/shop/src/Cart.php', '/var/www/shop/src/Checkout.php', '/var/www/shop/public/index.php']
    out = []
    seconds = 0
    for kind in kinds:
        seconds += rng.randrange(1, 300)
        stamp = '[17-Nov-2026 %02d:%02d:%02d Europe/Berlin]' % (10 + seconds // 3600, seconds // 60 % 60, seconds % 60)
        where = '%s on line %d' % (rng.choice(files), rng.randrange(10, 400))
        if kind == 'notice':
            out.append('%s PHP Notice:  Undefined index: %s in %s' % (stamp, rng.choice(['qty', 'coupon', 'lang']), where))
        elif kind == 'warning':
            out.append('%s PHP Warning:  Undefined variable $%s in %s' % (stamp, rng.choice(['total', 'user', 'items']), where))
        elif kind == 'deprecated':
            out.append('%s PHP Deprecated:  strftime(): Function strftime() is deprecated in %s' % (stamp, where))
        elif kind == 'fatal':
            out.append("%s PHP Fatal error:  Uncaught PDOException: SQLSTATE[HY000] [2002] Connection refused in %s:%d"
                       % (stamp, files[1], rng.randrange(10, 400)))
            out.append('Stack trace:')
            out.append("#0 %s(77): PDO->__construct('mysql:host=db;...', 'shop', Object(SensitiveParameterValue))" % files[1])
            out.append('#1 %s(12): Checkout->connect()' % files[2])
            out.append('#2 {main}')
            out.append('  thrown in %s on line %d' % (files[1], rng.randrange(10, 400)))
        elif kind == 'parse':
            out.append('%s PHP Parse error:  syntax error, unexpected token "}" in %s' % (stamp, where))
    return '\n'.join(out) + '\n'


def nginx_access_log():
    """nginx (combined format): 300 requests; the status decides the level (5xx error, 4xx warning);
    some query strings are very long."""
    rng = random.Random(8080)
    out = []
    seconds = 0
    statuses = [200] * 230 + [304] * 20 + [404] * 25 + [403] * 5 + [500] * 12 + [502] * 6 + [503] * 2
    rng.shuffle(statuses)
    agents = ['Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0 Safari/537.36',
              'Mozilla/5.0 (X11; Linux x86_64; rv:133.0) Gecko/20100101 Firefox/133.0', 'curl/8.5.0',
              'Googlebot/2.1 (+http://www.google.com/bot.html)']
    for i, status in enumerate(statuses):
        seconds += rng.randrange(0, 20)
        path = rng.choice(['/', '/shop/', '/shop/cart', '/api/products?page=%d' % rng.randrange(1, 30), '/static/app.js',
                           '/img/logo.png', '/wp-login.php'])
        if i % 60 == 7:  # a tracking link with a very long query string
            path = '/track?' + '&'.join('p%d=%s' % (k, ''.join(rng.choice('abcdef0123456789') for _ in range(32))) for k in range(80))
        out.append('%d.%d.%d.%d - - [17/Nov/2026:%02d:%02d:%02d +0100] "%s %s HTTP/1.1" %d %d "-" "%s"'
                   % (rng.randrange(1, 223), rng.randrange(256), rng.randrange(256), rng.randrange(1, 255),
                      11 + seconds // 3600, seconds // 60 % 60, seconds % 60, rng.choice(['GET', 'GET', 'POST']), path,
                      status, rng.randrange(0, 90000), rng.choice(agents)))
    return '\n'.join(out) + '\n'


def log_samples():
    write('log/services.log', services_log().encode('utf-8'))
    write('log/python-app.log', python_log().encode('utf-8'))
    write('log/php_error.log', php_error_log().encode('utf-8'))
    write('log/nginx-access.log', nginx_access_log().encode('utf-8'))


def log_line(n):
    ms = n * 7
    h, rest = divmod(ms // 1000 % 86400, 3600)
    m, s = divmod(rest, 60)
    if n % 97 == 0:
        level, text = 'ERROR', 'Connection refused while calling http://service:%d/api' % (9000 + n % 5)
    elif n % 13 == 0:
        level, text = 'WARN ', 'Slow response from db (%d ms)' % (1000 + n % 900)
    else:
        level, text = 'INFO ', 'Processed request #%d in %d ms' % (n, n % 250)
    return '2026-11-10 %02d:%02d:%02d.%03d %s [worker-%d] %s\n' % (h, m, s, ms % 1000, level, n % 16, text)


def write_large(name, target, produce, force, manifest):
    """produce(f, target) writes the file and returns its manifest entry."""
    path = os.path.join(LARGE, name)
    old = manifest.get(name)
    if not force and old and os.path.exists(path) and os.path.getsize(path) == old.get('size'):
        print('kept', path)
        return
    os.makedirs(LARGE, exist_ok=True)
    temp = path + '.part'
    with open(temp, 'wb', buffering=16 * MIB) as f:
        entry = produce(f, target)
    os.replace(temp, path)
    entry['size'] = os.path.getsize(path)
    manifest[name] = entry
    print('wrote %s (%.2f GiB)' % (path, entry['size'] / GIB))


def produce_log(f, target):
    written = 0
    n = 0
    errors = 0
    batch = 50000
    while written < target:
        lines = [log_line(i) for i in range(n, n + batch)]
        errors += sum(1 for i in range(n, n + batch) if i % 97 == 0)
        data = ''.join(lines).encode('ascii')
        f.write(data)
        written += len(data)
        n += batch
        if n % 5000000 == 0:
            print('  log: %.1f GiB' % (written / GIB), flush=True)
    last = 'END OF LOG %d lines\n' % n
    f.write(last.encode('ascii'))
    return {'newlines': n + 1, 'errorLines': errors, 'firstLine': log_line(0).rstrip('\n'),
            'lastLine': last.rstrip('\n'), 'errorText': 'Connection refused'}


def produce_json(f, target):
    f.write(b'[\n')
    written = 2
    n = 0
    batch = 20000
    while True:
        parts = []
        for i in range(n, n + batch):
            parts.append('  {"id": %d, "name": "user %d", "email": "user.%d@example.org", "active": %s, '
                         '"score": %d.%d, "tags": ["t%d", "t%d"], "address": {"city": "Köln", "zip": "%05d"}}'
                         % (i, i, i, 'true' if i % 2 else 'false', i % 100, i % 10, i % 7, i % 11, i % 100000))
        data = (',\n'.join(parts)).encode('utf-8')
        n += batch
        done = written + len(data) >= target
        f.write(data + (b'\n]\n' if done else b',\n'))
        written += len(data) + 2
        if done:
            break
        if n % 2000000 == 0:
            print('  json: %.1f GiB' % (written / GIB), flush=True)
    return {'newlines': n + 2, 'objects': n, 'lastId': n - 1}


def produce_long_line(f, target):
    f.write(b'{"items":[')
    written = 10
    n = 0
    first = True
    while written < target:
        chunk = ','.join('{"id":%d,"v":"%x"}' % (i, i * 2654435761 % 4294967296) for i in range(n, n + 10000))
        data = (chunk if first else ',' + chunk).encode('ascii')
        first = False
        f.write(data)
        written += len(data)
        n += 10000
    f.write(b']}')
    return {'newlines': 0, 'objects': n}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--large', action='store_true', help='also generate the large files')
    parser.add_argument('--log-gb', type=float, default=5)
    parser.add_argument('--json-gb', type=float, default=2)
    parser.add_argument('--long-line-mb', type=float, default=64)
    parser.add_argument('--force', action='store_true', help='rewrite large files that exist')
    args = parser.parse_args()

    small_samples()
    if not args.large:
        return
    manifest_path = os.path.join(LARGE, 'manifest.json')
    manifest = {}
    if os.path.exists(manifest_path):
        with open(manifest_path, encoding='utf-8') as f:
            manifest = json.load(f)
    for name, target, produce in (('huge.log', int(args.log_gb * GIB), produce_log),
                                  ('huge.json', int(args.json_gb * GIB), produce_json),
                                  ('long-line.json', int(args.long_line_mb * MIB), produce_long_line)):
        write_large(name, target, produce, args.force, manifest)
        with open(manifest_path, 'w', encoding='utf-8') as f:
            json.dump(manifest, f, indent=2)


if __name__ == '__main__':
    sys.exit(main())
