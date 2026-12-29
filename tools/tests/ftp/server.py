import sys
from pyftpdlib.authorizers import DummyAuthorizer
from pyftpdlib.handlers import FTPHandler
from pyftpdlib.servers import FTPServer
a = DummyAuthorizer(); a.add_user('u', 'p', sys.argv[1], perm='elradfmwMT')
FTPHandler.authorizer = a
FTPHandler.permit_foreign_addresses = False       # as real servers: only back to the caller
FTPServer(('10.88.0.1', 21), FTPHandler).serve_forever()
