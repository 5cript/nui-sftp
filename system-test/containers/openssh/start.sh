#!/bin/sh
# A host key of this container alone, then the public key that may log in as test and what its login shells run
# first, then sshd in the foreground with its log on stderr. Its file transfer cannot copy files on the server if the
# test asks for that.
ssh-keygen -q -t ed25519 -N "" -f /etc/ssh/ssh_host_ed25519_key || exit 1
if [ -n "$AUTHORIZED_KEY" ]; then
    echo "$AUTHORIZED_KEY" > /home/test/.ssh/authorized_keys
    chmod 600 /home/test/.ssh/authorized_keys
    chown test:test /home/test/.ssh/authorized_keys
fi
if [ -n "$LOGIN_SCRIPT" ]; then
    printf '%s\n' "$LOGIN_SCRIPT" > /home/test/.profile
    chown test:test /home/test/.profile
fi
if [ -n "$WITHOUT_SERVER_SIDE_COPY" ]; then
    sed -i 's|^Subsystem sftp .*|& -P copy-data|' /etc/ssh/sshd_config
fi
exec /usr/sbin/sshd -D -e
