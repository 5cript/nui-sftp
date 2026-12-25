# Squid, an HTTP proxy, for the system tests. It only opens tunnels (CONNECT), to the ports of the SSH and FTP
# servers. squid-open.conf lets every client through, squid-login.conf only one that logs in (Basic) with the user in
# passwd. User and password are mirrored in framework/proxy_server.ts.
FROM alpine:3.24
RUN apk add --no-cache squid
COPY common.conf squid-open.conf squid-login.conf passwd /etc/squid/
EXPOSE 3128
CMD ["/usr/sbin/squid", "-N", "-d", "1", "-f", "/etc/squid/squid-open.conf"]
