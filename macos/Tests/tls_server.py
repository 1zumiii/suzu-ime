"""自签证书的 HTTPS 服务，只监听 127.0.0.1。参数是放证书的文件夹，第一行输出端口。"""
import http.server
import ssl
import subprocess
import sys

folder = sys.argv[1]
subprocess.run(["/usr/bin/openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", "/CN=127.0.0.1",
                "-keyout", folder + "/key.pem", "-out", folder + "/cert.pem"], check=True, stderr=subprocess.DEVNULL)


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        print("GET", flush=True)    # 证书不可信时不该走到这里
        self.send_response(200)
        self.end_headers()

    def log_message(self, *args):
        pass


server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain(folder + "/cert.pem", folder + "/key.pem")
server.socket = context.wrap_socket(server.socket, server_side=True)
server.handle_error = lambda *args: None
print(server.server_port, flush=True)
server.serve_forever()
