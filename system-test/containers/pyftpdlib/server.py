# An FTP server whose FEAT lists neither MLST nor SIZE: they are left out of the commands it knows. Its root is the
# container's, a login starts in the home, so paths are the same as on the other servers.
from pyftpdlib.authorizers import DummyAuthorizer
from pyftpdlib.handlers import FTPHandler
from pyftpdlib.servers import FTPServer

user = "test"
home = "/home/test"
withoutLookups = {
    name: description for name, description in FTPHandler.proto_cmds.items() if name not in ("MLST", "MLSD", "SIZE")
}
authorizer = DummyAuthorizer()
authorizer.add_user(user, "test", "/", perm="elradfmwMT")


class Handler(FTPHandler):
    proto_cmds = withoutLookups
    passive_ports = range(30000, 31000)

    def on_login(self, username):
        self.fs.cwd = home


Handler.authorizer = authorizer
FTPServer(("0.0.0.0", 2121), Handler).serve_forever()
