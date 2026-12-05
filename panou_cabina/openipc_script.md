mkdir -p /var/www/cgi-bin
cat << 'EOF' > /var/www/cgi-bin/defect.cgi
#!/bin/sh

DOM="alerte-ascensoare-6132.twil.io"
LIFT="lift1"
TOKEN="<TOKEN_LIFT1>"

# Trimitem cererea POST securizata cu header x-api-key catre Twilio
HTTP_CODE=$(curl -s -o /tmp/twilio_resp.txt -w "%{http_code}" \
  -X POST \
  -H "x-api-key: ${TOKEN}" \
  "https://${DOM}/defect-call?lift=${LIFT}")

RESP_BODY=$(cat /tmp/twilio_resp.txt 2>/dev/null)

echo "Status: ${HTTP_CODE}"
echo "Content-type: text/plain"
echo ""
echo "${HTTP_CODE} ${RESP_BODY}"
EOF
chmod +x /var/www/cgi-bin/defect.cgi
