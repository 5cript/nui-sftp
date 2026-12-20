# Dante, a SOCKS5 proxy, for the system tests. sockd-open.conf lets every client through, sockd-login.conf only one
# that logs in as the user made here. User and password are mirrored in framework/proxy_server.ts.
FROM alpine:3.24
RUN apk add --no-cache dante-server \
    && adduser -D -H -s /sbin/nologin proxyuser \
    && echo 'proxyuser:proxypass' | chpasswd
COPY sockd-open.conf sockd-login.conf /etc/
EXPOSE 1080
CMD ["/usr/sbin/sockd", "-f", "/etc/sockd-open.conf"]
