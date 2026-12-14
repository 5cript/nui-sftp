# vsftpd for the system tests, plain FTP. Its FEAT lists SIZE but no MLST, so saves are checked through SIZE and the
# listing. User and password are mirrored in framework/ftp_server.ts. Run with --init: vsftpd as PID 1 crashes when a
# session ends.
FROM alpine:3.24
RUN apk add --no-cache vsftpd \
    && adduser -D -s /bin/sh test \
    && echo 'test:test' | chpasswd \
    && mkdir -p /var/run/vsftpd/empty
COPY vsftpd.conf /etc/vsftpd/vsftpd.conf
EXPOSE 21
CMD ["/usr/sbin/vsftpd", "/etc/vsftpd/vsftpd.conf"]
