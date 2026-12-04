#!/usr/bin/env python3
"""Batería de pruebas de carga y concurrencia contra db_server (Trabajo Final EDA).

Requisitos: servidor levantado y datos generados con `db_populate` (usa data/csv/*.csv
como ORÁCULO independiente: los resultados del servidor se comparan fila por fila).

Uso: python3 scripts/concurrency_test.py [--host 127.0.0.1] [--port 5432] [--data data] [--clients 6]
Pruebas:
  1. Proyección completa y parcial            4. Concurrencia sobre la MISMA tabla (N clientes)
  2. Filtros simples y compuestos (AND/OR)    5. Errores y desconexiones abruptas (SIGINT/SIGKILL)
  3. Consultas sin coincidencias
"""
import argparse, csv, os, signal, socket, struct, subprocess, sys, threading, time

def f32(x):  # binary32, igual que el almacenamiento y la regla de comparación del servidor
    return struct.unpack('f', struct.pack('f', float(x)))[0]

# ---------------------------------------------------------------- protocolo
def send_frame(sock, text):
    data = text.encode('utf-8')
    sock.sendall(struct.pack('>I', len(data)) + data)

def recv_exact(sock, n):
    buf = b''
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError('el servidor cerró la conexión')
        buf += chunk
    return buf

def recv_frame(sock):
    (n,) = struct.unpack('>I', recv_exact(sock, 4))
    return recv_exact(sock, n).decode('utf-8')

def unescape(s):
    out, i = [], 0
    while i < len(s):
        if s[i] == '\\' and i + 1 < len(s):
            i += 1
            out.append({'t': '\t', 'n': '\n', 'r': '\r'}.get(s[i], s[i]))
        else:
            out.append(s[i])
        i += 1
    return ''.join(out)

def parse_response(text):
    lines = [l for l in text.split('\n') if l]
    head = lines[0].split('\t')
    resp = {'ok': head[0] == 'OK', 'kind': head[1] if len(head) > 1 else '', 'cols': [], 'rows': [], 'msgs': [], 'stats': {}}
    for l in lines[1:]:
        f = l.split('\t')
        if f[0] == 'COLUMNS': resp['cols'] = [unescape(x) for x in f[1:]]
        elif f[0] == 'ROW': resp['rows'].append([unescape(x) for x in f[1:]])
        elif f[0] == 'MSG': resp['msgs'].append(unescape(f[1]) if len(f) > 1 else '')
        elif f[0] == 'STATS': resp['stats'] = dict(x.split('=', 1) for x in f[1:])
    return resp

class Client:
    def __init__(self, host, port):
        self.sock = socket.create_connection((host, port), timeout=30)
    def query(self, sql):
        send_frame(self.sock, sql)
        return parse_response(recv_frame(self.sock))
    def close(self):
        self.sock.close()

# ---------------------------------------------------------------- oráculo
def load(data_dir):
    tables = {}
    for name in ('usuarios', 'productos', 'pedidos'):
        with open(os.path.join(data_dir, 'csv', name + '.csv'), encoding='utf-8') as fh:
            r = list(csv.reader(fh))
        tables[name] = (r[0], r[1:])
    return tables

def expected(tables, table, cols, pred):
    header, rows = tables[table]
    idx = [header.index(c) for c in cols]
    return [[row[i] for i in idx] for row in rows if pred(dict(zip(header, row)))]

# Cada caso: (descripción, sql, tabla, columnas proyectadas, predicado Python)
def battery(tables):
    allcols = lambda t: tables[t][0]
    T = lambda r: True
    return [
        ('SELECT * (usuarios)', 'SELECT * FROM usuarios;', 'usuarios', allcols('usuarios'), T),
        ('SELECT * (productos)', 'SELECT * FROM productos;', 'productos', allcols('productos'), T),
        ('SELECT * (pedidos)', 'SELECT * FROM pedidos;', 'pedidos', allcols('pedidos'), T),
        ('proyección parcial', 'SELECT nombre, edad FROM usuarios;', 'usuarios', ['nombre', 'edad'], T),
        ('INT >', 'SELECT id, edad FROM usuarios WHERE edad > 45;', 'usuarios', ['id', 'edad'], lambda r: int(r['edad']) > 45),
        ('INT <=', 'SELECT id FROM usuarios WHERE edad <= 22;', 'usuarios', ['id'], lambda r: int(r['edad']) <= 22),
        ('INT <>', 'SELECT id FROM usuarios WHERE edad <> 30;', 'usuarios', ['id'], lambda r: int(r['edad']) != 30),
        ('VARCHAR =', "SELECT id FROM usuarios WHERE nombre = 'Sofía Ñahui';", 'usuarios', ['id'], lambda r: r['nombre'] == 'Sofía Ñahui'),
        ('BOOLEAN =', 'SELECT id FROM usuarios WHERE activo = true;', 'usuarios', ['id'], lambda r: r['activo'] == 'true'),
        ('FLOAT >', 'SELECT id, precio FROM productos WHERE precio > 750.5;', 'productos', ['id', 'precio'], lambda r: f32(r['precio']) > f32('750.5')),
        ('FLOAT <= (promoción INT)', 'SELECT id FROM pedidos WHERE total <= 100;', 'pedidos', ['id'], lambda r: f32(r['total']) <= 100.0),
        ('AND', 'SELECT id FROM usuarios WHERE edad >= 30 AND activo = true;', 'usuarios', ['id'], lambda r: int(r['edad']) >= 30 and r['activo'] == 'true'),
        ('OR', 'SELECT id FROM productos WHERE stock = 0 OR precio < 5;', 'productos', ['id'], lambda r: int(r['stock']) == 0 or f32(r['precio']) < 5.0),
        ('AND/OR precedencia', 'SELECT id FROM usuarios WHERE edad < 20 OR edad > 60 AND activo = true;', 'usuarios', ['id'],
         lambda r: int(r['edad']) < 20 or (int(r['edad']) > 60 and r['activo'] == 'true')),
        ('tres tipos mezclados', "SELECT id, titulo FROM productos WHERE precio > 100 AND stock < 50 AND titulo > 'M';", 'productos', ['id', 'titulo'],
         lambda r: f32(r['precio']) > 100.0 and int(r['stock']) < 50 and r['titulo'] > 'M'),
        ('índice B+ (id =)', 'SELECT * FROM usuarios WHERE id = 777;', 'usuarios', allcols('usuarios'), lambda r: r['id'] == '777'),
        ('FK sin índice', 'SELECT id, total FROM pedidos WHERE usuario_id = 123;', 'pedidos', ['id', 'total'], lambda r: r['usuario_id'] == '123'),
    ]

NO_MATCH = [
    ('sin coincidencias INT', 'SELECT * FROM usuarios WHERE edad > 500;'),
    ('sin coincidencias VARCHAR', "SELECT id FROM usuarios WHERE nombre = 'Nadie Existe';"),
    ('sin coincidencias FLOAT', 'SELECT * FROM productos WHERE precio < 0;'),
    ('sin coincidencias con índice', 'SELECT * FROM pedidos WHERE id = 99999999;'),
]
BAD = [
    ('léxico', 'SELECT @ FROM usuarios;', 'LEXICO'),
    ('léxico (cadena sin cerrar)', "SELECT * FROM usuarios WHERE nombre = 'abc;", 'LEXICO'),
    ('sintáctico', 'SELECT FROM usuarios;', 'SINTACTICO'),
    ('sintáctico (falta ;)', 'SELECT * FROM usuarios', 'SINTACTICO'),
    ('semántico: tabla', 'SELECT * FROM fantasmas;', 'SEMANTICO'),
    ('semántico: columna', 'SELECT sueldo FROM usuarios;', 'SEMANTICO'),
    ('semántico: tipos', 'SELECT * FROM usuarios WHERE nombre > 5;', 'SEMANTICO'),
]

results = []
lock = threading.Lock()
def check(name, cond, detail=''):
    with lock:
        results.append((name, bool(cond), detail))
    print(('  [PASS] ' if cond else '  [FAIL] ') + name + (('  -> ' + detail) if detail and not cond else ''), flush=True)

def run_case(client, tables, case):
    desc, sql, table, cols, pred = case
    r = client.query(sql)
    exp = expected(tables, table, cols, pred)
    return r['ok'] and r['cols'] == cols and r['rows'] == exp, f'{desc}: esperadas {len(exp)} filas, recibidas {len(r["rows"])}'

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--host', default='127.0.0.1'); ap.add_argument('--port', type=int, default=5432)
    ap.add_argument('--data', default='data'); ap.add_argument('--clients', type=int, default=6)
    ap.add_argument('--client-bin', default='build/db_client')
    a = ap.parse_args()
    tables = load(a.data)
    for t, (_, rows) in tables.items():
        assert len(rows) >= 1000, f'{t} tiene menos de 1000 registros'
    cases = battery(tables)

    print(f'== 1-3. Proyección, filtros simples/compuestos y consultas sin coincidencias (1 cliente)')
    c = Client(a.host, a.port)
    for case in cases:
        ok, detail = run_case(c, tables, case)
        check(case[0], ok, detail)
    for desc, sql in NO_MATCH:
        r = c.query(sql)
        check(desc, r['ok'] and r['rows'] == [], f'ok={r["ok"]} filas={len(r["rows"])}')
    r = c.query('SELECT id FROM usuarios WHERE id = 5;')
    check('la conexión sigue viva tras 0 filas', r['ok'] and r['rows'] == [['5']])
    c.close()

    print(f'\n== 4. {a.clients} clientes simultáneos consultando las MISMAS tablas (sin mezcla de tramas)')
    barrier = threading.Barrier(a.clients)
    timings, errors_seen = [], []
    def worker(k):
        try:
            cl = Client(a.host, a.port)
            barrier.wait()
            t0 = time.time()
            for i in range(len(cases) * 2):
                case = cases[(k * 5 + i) % len(cases)]
                ok, detail = run_case(cl, tables, case)
                if not ok:
                    errors_seen.append(f'cliente {k}: {detail}')
            with lock:
                timings.append(time.time() - t0)
            cl.close()
        except Exception as e:
            errors_seen.append(f'cliente {k}: excepción {e!r}')
    threads = [threading.Thread(target=worker, args=(k,)) for k in range(a.clients)]
    t0 = time.time()
    [t.start() for t in threads]; [t.join() for t in threads]
    check(f'{a.clients} clientes x {len(cases) * 2} consultas, todos los resultados exactos', not errors_seen, '; '.join(errors_seen[:3]))
    print(f'     tiempo total {time.time() - t0:.2f}s, por cliente: ' + ', '.join(f'{x:.2f}s' for x in sorted(timings)))

    print('\n== 5. Aislamiento de errores y desconexiones abruptas')
    # 5a. clientes que envían basura mientras otros consultan normalmente
    stop = threading.Event()
    bad_failures = []
    def good_client():
        cl = Client(a.host, a.port)
        i = 0
        while not stop.is_set():
            ok, detail = run_case(cl, tables, cases[i % len(cases)])
            if not ok: bad_failures.append(detail)
            i += 1
        cl.close()
    goods = [threading.Thread(target=good_client) for _ in range(3)]
    [g.start() for g in goods]
    bad = Client(a.host, a.port)
    for desc, sql, kind in BAD:
        r = bad.query(sql)
        check(f'error {desc} -> ERROR {kind}', (not r['ok']) and r['kind'] == kind and r['msgs'], f'{r["kind"]} {r["msgs"]}')
    r = bad.query('SELECT id FROM usuarios WHERE id = 1;')
    check('la sesión que cometió errores sigue funcionando', r['ok'] and r['rows'] == [['1']])
    # 5b. desconexiones abruptas: socket cerrado sin leer, a mitad de trama, y proceso db_client matado
    for i in range(10):
        s = socket.create_connection((a.host, a.port)); send_frame(s, 'SELECT * FROM pedidos;'); s.close()
        s = socket.create_connection((a.host, a.port)); s.sendall(struct.pack('>I', 500) + b'SELECT'); s.close()
        s = socket.create_connection((a.host, a.port)); s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
        send_frame(s, 'SELECT * FROM productos;'); s.close()  # RST
    if os.path.exists(a.client_bin):
        for sig in (signal.SIGINT, signal.SIGKILL):
            p = subprocess.Popen([a.client_bin, a.host, str(a.port)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            p.stdin.write(b'SELECT * FROM pedidos;\n'); p.stdin.flush(); time.sleep(0.05)
            p.send_signal(sig); p.wait()
        check('db_client terminado con Ctrl+C (SIGINT) y SIGKILL a mitad de consulta', True)
    time.sleep(0.5)
    stop.set(); [g.join() for g in goods]
    check('los clientes normales no vieron ningún error durante el caos', not bad_failures, '; '.join(bad_failures[:3]))
    r = bad.query('SELECT * FROM usuarios WHERE id = 2;')
    check('el servidor sigue atendiendo tras las desconexiones', r['ok'] and len(r['rows']) == 1)
    bad.close()

    failed = [n for n, ok, _ in results if not ok]
    print(f'\nRESUMEN: {len(results) - len(failed)}/{len(results)} verificaciones correctas')
    if failed:
        print('FALLARON:', *failed, sep='\n  - ')
        sys.exit(1)

if __name__ == '__main__':
    main()
