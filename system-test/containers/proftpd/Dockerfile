# ProFTPD for the system tests, plain FTP. Its FEAT lists MLST and SIZE. User and password are mirrored in
# framework/ftp_server.ts.
FROM alpine:3.24
RUN apk add --no-cache proftpd \
    && adduser -D -s /bin/sh test \
    && echo 'test:test' | chpasswd \
    && mkdir -p /run/proftpd
COPY proftpd.conf /etc/proftpd/proftpd.conf
EXPOSE 21
CMD ["/usr/sbin/proftpd", "--nodaemon", "--config", "/etc/proftpd/proftpd.conf"]
