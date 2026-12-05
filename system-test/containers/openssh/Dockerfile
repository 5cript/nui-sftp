# OpenSSH with its sftp-server for the system tests. A container makes its host key when it starts, so every test
# meets a server that nothing has seen before. User and password are mirrored in framework/ssh_server.ts.
FROM alpine:3.24
RUN apk add --no-cache openssh-server openssh-sftp-server \
    && adduser -D -s /bin/sh test \
    && echo 'test:test' | chpasswd \
    && mkdir -p /home/test/.ssh \
    && chmod 700 /home/test/.ssh \
    && chown test:test /home/test/.ssh
COPY sshd_config /etc/ssh/sshd_config
COPY start.sh /usr/local/sbin/start.sh
RUN chmod 755 /usr/local/sbin/start.sh
EXPOSE 22
CMD ["/usr/local/sbin/start.sh"]
