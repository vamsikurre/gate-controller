"""Get the ONVIF snapshot URI (WS-Security UsernameToken digest)."""
import base64, hashlib, os, re, sys, datetime, urllib.request
ip, user, pw = sys.argv[1:4]
def soap(url, body):
    nonce = os.urandom(16); created = datetime.datetime.utcnow().strftime('%Y-%m-%dT%H:%M:%SZ')
    digest = base64.b64encode(hashlib.sha1(nonce + created.encode() + pw.encode()).digest()).decode()
    env = f'''<s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope"><s:Header><Security xmlns="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd"><UsernameToken><Username>{user}</Username><Password Type="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-username-token-profile-1.0#PasswordDigest">{digest}</Password><Nonce EncodingType="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-soap-message-security-1.0#Base64Binary">{base64.b64encode(nonce).decode()}</Nonce><Created xmlns="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd">{created}</Created></UsernameToken></Security></s:Header><s:Body>{body}</s:Body></s:Envelope>'''
    r = urllib.request.Request(url, env.encode(), {'Content-Type': 'application/soap+xml'})
    return urllib.request.urlopen(r, timeout=10).read().decode()
dev = f'http://{ip}/onvif/device_service'
caps = soap(dev, '<GetCapabilities xmlns="http://www.onvif.org/ver10/device/wsdl"><Category>Media</Category></GetCapabilities>')
media = re.search(r'Media>.*?XAddr>([^<]+)<', caps, re.S).group(1)
prof = soap(media, '<GetProfiles xmlns="http://www.onvif.org/ver10/media/wsdl"/>')
tokens = re.findall(r'Profiles[^>]*token="([^"]+)"', prof)
for t in tokens[:3]:
    u = soap(media, f'<GetSnapshotUri xmlns="http://www.onvif.org/ver10/media/wsdl"><ProfileToken>{t}</ProfileToken></GetSnapshotUri>')
    m = re.search(r'Uri>([^<]+)<', u)
    print(t, m.group(1).replace('&amp;', '&') if m else 'none')
