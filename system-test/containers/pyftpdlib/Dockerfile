# pyftpdlib for the system tests, plain FTP, as a server that offers neither MLST nor SIZE: nothing tells what a save
# would replace. It runs as the user it serves, so files of the server belong to that user. server.py sets user and
# password, framework/ftp_server.ts mirrors them.
FROM alpine:3.24
RUN apk add --no-cache py3-pyftpdlib \
    && adduser -D -s /bin/sh test
COPY server.py /usr/local/sbin/server.py
USER test
EXPOSE 2121
CMD ["python3", "-I", "/usr/local/sbin/server.py"]
