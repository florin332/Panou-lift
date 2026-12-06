## Stare curenta Twilio

- Functions Service: `alerte-ascensoare-6132.twil.io`.
- Sync Service: `panou-lift-cooldown`, SID `IS4b06037569ff7a8c61e584b31a5ac83e`.
- Sync Map: `cooldowns`, SID `MP971bb73951f3bd4899142e0440a58e1d`.
- `SYNC_SERVICE_SID` si `SYNC_MAP_SID` sunt salvate in Environment Variables. Valorile sunt mascate in consola si nu au putut fi comparate vizual cu SID-urile de mai sus.
- Toate cele cinci functii au modificarile salvate si deploy-ul este finalizat. Consola confirma `Latest version is deployed` pentru functia deschisa.
- Testele de mai jos pot fi rulate pe versiunea curenta. Dupa modificari viitoare, salveaza functiile afectate si ruleaza din nou `Deploy All`.

## Test de pe PC

Testul cheama endpoint-ul public `/defect-call` si initiaza un apel telefonic real catre `TEHNICIAN_1`; pot exista costuri Twilio. Cooldown-ul pentru defecte este de 120 secunde per ascensor.

In Windows PowerShell:

```powershell
$secure = Read-Host "TOKEN_LIFT1" -AsSecureString
$token = [System.Net.NetworkCredential]::new("", $secure).Password

try {
  $response = Invoke-WebRequest `
    -Method Post `
    -Uri "https://alerte-ascensoare-6132.twil.io/defect-call?lift=lift1" `
    -Headers @{ "x-api-key" = $token }
  $response.StatusCode
  $response.Content
}
finally {
  Remove-Variable token, secure -ErrorAction SilentlyContinue
}
```

`200` cu `OK` inseamna ca Twilio a acceptat cererea, nu confirma ca apelul a fost raspuns. Verifica apoi Call Logs si logurile Functions. `401` indica o problema cu tokenul/headerul, iar `429` indica un cooldown activ. Apelurile se testeaza cate unul.

## Firmware Marble

Proiectul foloseste `groundstudio_marble_pico` (RP2040, Arduino) si `Ethernet_Generic` pentru W5500. Firmware-ul nu are inca un client Twilio; nu este necesar un Twilio SDK pe placa. Integrarea ulterioara necesita cod firmware care trimite un `POST` HTTPS la `/defect-call?lift=lift1`, cu header `x-api-key` si TLS validat pentru domeniul Twilio. Testul PowerShell nu necesita modificari pe placa.

## Functii

1. functia apel-inapoi - protected

function normalizeE164(num) {
  if (!num) return '';
  const digits = String(num).replace(/[^\d+]/g, '');
  if (digits.startsWith('+')) return digits;
  if (digits.startsWith('00')) return '+' + digits.slice(2);
  if (digits.startsWith('0') && digits.length === 10) return '+4' + digits;
  return '+' + digits;
}

exports.handler = function(context, event, callback) {
  const twiml = new Twilio.twiml.VoiceResponse();
  const baseUrl = `https://${context.DOMAIN_NAME}`;
  const caller = normalizeE164(event.From);
  const digits = event.Digits;

  const numereAutorizate = [
    normalizeE164(context.TEHNICIAN_1),
    normalizeE164(context.TEHNICIAN_2)
  ].filter(Boolean);

  if (!caller || !numereAutorizate.includes(caller)) {
    twiml.reject({ reason: 'rejected' });
    return callback(null, twiml);
  }

  if (digits === '1' || digits === '2' || digits === '3') {
    const sipDomain = context.SIP_DOMAIN || ('sip-69t' + '.sip.twilio.com');
    const dial = twiml.dial({
      timeout: 20,
      timeLimit: 180
    });
    dial.sip(`sip:lift${digits}@${sipDomain}`);
    return callback(null, twiml);
  }

  const gather = twiml.gather({
    numDigits: 1,
    action: '/apel-inapoi',
    timeout: 8
  });
  gather.play(`${baseUrl}/inapoi.mp3`);

  twiml.hangup();
  return callback(null, twiml);
};


2. functia whisper-confirm - protected:

exports.handler = async function(context, event, callback) {
  const twiml = new Twilio.twiml.VoiceResponse();
  const baseUrl = `https://${context.DOMAIN_NAME}`;

  try {
    const lift = (event.lift || '').toLowerCase();
    const tip = event.tip || '';
    const digits = event.Digits;

    const rawStep = event.step === undefined ? '0' : String(event.step);
    if (
      !['lift1', 'lift2', 'lift3'].includes(lift) ||
      !['pasager', 'defect'].includes(tip) ||
      !/^\d+$/.test(rawStep)
    ) {
      twiml.hangup();
      return callback(null, twiml);
    }
    const step = Number(rawStep);

    // 1. Tehnicianul a confirmat cu tasta 1
    if (digits === '1') {
      if (tip === 'pasager') {
        twiml.play(`${baseUrl}/legatura.mp3`);
      } else {
        twiml.play(`${baseUrl}/confirmare_${lift}.mp3`);
        twiml.hangup();
      }
      return callback(null, twiml);
    }

    // 2. Gather a expirat fara tasta (timeout) SAU a primit o tasta gresita
    if (event.gatherDone === '1') {
      if (tip === 'defect') {
        const tehnicieni = [context.TEHNICIAN_1, context.TEHNICIAN_2]
          .map(nr => (nr || '').trim())
          .filter(nr => /^\+\d{8,15}$/.test(nr));

        const nextStep = step + 1;
        const callerId = (context.CALLER_ID || '').trim();

        if (nextStep >= 1 && nextStep < tehnicieni.length && /^\+\d{8,15}$/.test(callerId)) {
          const client = context.getTwilioClient();

          // Idempotency pe CallSid: prevenim escaladarea dubla la retry webhook Twilio
          let poateEscaladara = true;
          if (event.CallSid && context.SYNC_SERVICE_SID && context.SYNC_MAP_SID) {
            try {
              await client.sync.v1.services(context.SYNC_SERVICE_SID)
                .syncMaps(context.SYNC_MAP_SID)
                .syncMapItems.create({
                  key: `esc-${event.CallSid}`,
                  data: { step: nextStep },
                  ttl: 60
                });
            } catch (syncErr) {
              if (syncErr.status === 409) {
                poateEscaladara = false; // Deja escaladat de un webhook anterior
              }
            }
          }

          if (poateEscaladara) {
            await client.calls.create({
              url: `${baseUrl}/whisper-confirm?lift=${lift}&tip=defect&step=${nextStep}`,
              statusCallback: `${baseUrl}/defect-status?lift=${lift}&step=${nextStep + 1}`,
              statusCallbackEvent: ['completed'],
              timeout: 25,
              timeLimit: 60,
              to: tehnicieni[nextStep],
              from: callerId
            });
          }
        }
      }
      twiml.hangup();
      return callback(null, twiml);
    }

    // 3. Redare mesaj alerta + asteptare confirmare
    const fisierAlerta = (tip === 'pasager')
      ? `${baseUrl}/pasager_${lift}.mp3`
      : `${baseUrl}/defect_${lift}.mp3`;

    const gather = twiml.gather({
      numDigits: 1,
      action: `/whisper-confirm?lift=${lift}&tip=${tip}&step=${step}&gatherDone=1`,
      timeout: 8,
      actionOnEmptyResult: true
    });
    gather.play(fisierAlerta);

    twiml.hangup();
    return callback(null, twiml);
  } catch (err) {
    console.error('Eroare neasteptata in whisper-confirm:', err.message);
    twiml.hangup();
    return callback(null, twiml);
  }
};



3. functia defect-status - protected:

exports.handler = async function(context, event, callback) {
  const client = context.getTwilioClient();
  const baseUrl = `https://${context.DOMAIN_NAME}`;
  const lift = (event.lift || '').toLowerCase();
  const callStatus = event.CallStatus;

  if (!['lift1', 'lift2', 'lift3'].includes(lift)) {
    return callback(null, 'Lift invalid');
  }

  const rawStep = String(event.step || '');
  if (!/^\d+$/.test(rawStep)) {
    return callback(null, 'Parametru step invalid');
  }
  const step = Number(rawStep);

  // Apelurile raspunse sunt escaladate doar de whisper-confirm
  const nepreluat = ['no-answer', 'busy', 'failed', 'canceled'].includes(callStatus);
  if (!nepreluat) {
    return callback(null, 'Apel confirmat si finalizat');
  }

  // Validare stricta E.164 pentru numerele tehnicienilor si CALLER_ID
  const tehnicieni = [context.TEHNICIAN_1, context.TEHNICIAN_2]
    .map(nr => (nr || '').trim())
    .filter(nr => /^\+\d{8,15}$/.test(nr));

  const callerId = (context.CALLER_ID || '').trim();
  if (!/^\+\d{8,15}$/.test(callerId)) {
    console.error('CALLER_ID lipsa sau invalid in Environment Variables');
    return callback(null, 'Configurare CALLER_ID invalida');
  }

  if (step < 1 || step >= tehnicieni.length) {
    return callback(null, 'Toti tehnicienii au fost apelati');
  }

  // Idempotency pe CallSid: prevenim escaladarea dubla la retry webhook Twilio
  if (event.CallSid && context.SYNC_SERVICE_SID && context.SYNC_MAP_SID) {
    try {
      await client.sync.v1.services(context.SYNC_SERVICE_SID)
        .syncMaps(context.SYNC_MAP_SID)
        .syncMapItems.create({
          key: `status-esc-${event.CallSid}`,
          data: { step },
          ttl: 60
        });
    } catch (syncErr) {
      if (syncErr.status === 409) {
        return callback(null, 'Escaladare deja procesata pentru acest CallSid');
      }
      // Daca Sync are o eroare tranzitorie, logam dar continuam apelul de urgenta
      console.error('Avertisment Sync idempotency in defect-status:', syncErr.message);
    }
  }

  try {
    await client.calls.create({
      url: `${baseUrl}/whisper-confirm?lift=${lift}&tip=defect&step=${step}`,
      statusCallback: `${baseUrl}/defect-status?lift=${lift}&step=${step + 1}`,
      statusCallbackEvent: ['completed'],
      timeout: 25,
      timeLimit: 60,
      to: tehnicieni[step],
      from: callerId
    });
    return callback(null, 'Escaladat');
  } catch (err) {
    return callback(err);
  }
};



4. functia defect-call - public:

const COOLDOWN_MS = 120000; // 2 minute protectie anti-spam per ascensor

async function acquireCooldown(client, context, key, cooldownMs) {
  if (!context.SYNC_SERVICE_SID || !context.SYNC_MAP_SID) {
    throw new Error('Lipsesc SYNC_SERVICE_SID sau SYNC_MAP_SID');
  }

  const items = client.sync.v1.services(context.SYNC_SERVICE_SID)
    .syncMaps(context.SYNC_MAP_SID).syncMapItems;
  const now = Date.now();
  const data = { lastTrigger: now };
  const ttl = Math.ceil(cooldownMs / 1000);
  let item;

  try {
    item = await items(key).fetch();
  } catch (err) {
    if (err.status !== 404 && err.code !== 20404) throw err;
    try {
      return await items.create({ key, data, ttl });
    } catch (createErr) {
      if (createErr.status === 409) return null;
      throw createErr;
    }
  }

  if (now - Number(item.data.lastTrigger || 0) < cooldownMs) return null;

  try {
    return await items(key).update({ data, ifMatch: item.revision, ttl });
  } catch (err) {
    // Daca item-ul a expirat prin TTL intre fetch() si update(), il recream
    if (err.status === 404 || err.code === 20404) {
      try {
        return await items.create({ key, data, ttl });
      } catch (createErr) {
        if (createErr.status === 409) return null;
        throw createErr;
      }
    }
    if (err.status === 409 || err.status === 412) return null;
    throw err;
  }
}

exports.handler = async function(context, event, callback) {
  const headers = (event.request && event.request.headers) || {};
  const tokenPrimit = headers['x-api-key'];
  const lift = (event.lift || '').toLowerCase();

  const tokenuriValide = {
    lift1: context.TOKEN_LIFT1,
    lift2: context.TOKEN_LIFT2,
    lift3: context.TOKEN_LIFT3
  };

  if (!tokenuriValide[lift] || !tokenPrimit || tokenPrimit !== tokenuriValide[lift]) {
    const response = new Twilio.Response();
    response.setStatusCode(401);
    response.setBody('Acces neautorizat');
    return callback(null, response);
  }

  const client = context.getTwilioClient();
  const baseUrl = `https://${context.DOMAIN_NAME}`;
  let cooldownItem;

  try {
    cooldownItem = await acquireCooldown(client, context, `defect-${lift}`, COOLDOWN_MS);
    if (!cooldownItem) {
      const response = new Twilio.Response();
      response.setStatusCode(429);
      response.setBody('Alerta deja activa pentru acest ascensor');
      return callback(null, response);
    }

    await client.calls.create({
      url: `${baseUrl}/whisper-confirm?lift=${lift}&tip=defect&step=0`,
      statusCallback: `${baseUrl}/defect-status?lift=${lift}&step=1`,
      statusCallbackEvent: ['completed'],
      timeout: 25,
      timeLimit: 60,
      to: context.TEHNICIAN_1,
      from: context.CALLER_ID
    });
    return callback(null, 'OK');
  } catch (err) {
    if (cooldownItem) {
      try {
        await client.sync.v1.services(context.SYNC_SERVICE_SID)
          .syncMaps(context.SYNC_MAP_SID).syncMapItems(cooldownItem.key)
          .remove({ ifMatch: cooldownItem.revision });
      } catch (releaseErr) {
        console.error('Nu s-a putut elibera cooldown-ul defect:', releaseErr.message);
      }
    }
    return callback(err);
  }
};


5. functia apel-pasager - protected:

const PASSENGER_COOLDOWN_MS = 60000; // 60 sec protectie per ascensor la step 0

async function acquirePassengerCooldown(client, context, key, cooldownMs) {
  if (!context.SYNC_SERVICE_SID || !context.SYNC_MAP_SID) {
    throw new Error('Lipsesc SYNC_SERVICE_SID sau SYNC_MAP_SID');
  }

  const items = client.sync.v1.services(context.SYNC_SERVICE_SID)
    .syncMaps(context.SYNC_MAP_SID).syncMapItems;
  const now = Date.now();
  const data = { lastTrigger: now };
  const ttl = Math.ceil(cooldownMs / 1000);
  let item;

  try {
    item = await items(key).fetch();
  } catch (err) {
    if (err.status !== 404 && err.code !== 20404) throw err;
    try {
      return await items.create({ key, data, ttl });
    } catch (createErr) {
      if (createErr.status === 409) return null;
      throw createErr;
    }
  }

  if (now - Number(item.data.lastTrigger || 0) < cooldownMs) return null;

  try {
    return await items(key).update({ data, ifMatch: item.revision, ttl });
  } catch (err) {
    if (err.status === 404 || err.code === 20404) {
      try {
        return await items.create({ key, data, ttl });
      } catch (createErr) {
        if (createErr.status === 409) return null;
        throw createErr;
      }
    }
    if (err.status === 409 || err.status === 412) return null;
    throw err;
  }
}

exports.handler = async function(context, event, callback) {
  const twiml = new Twilio.twiml.VoiceResponse();
  const baseUrl = `https://${context.DOMAIN_NAME}`;
  const fromUri = (event.From || '').toLowerCase();
  const dialStatus = event.DialCallStatus;
  const dialBridged = event.DialBridged;
  const parentCallStatus = event.CallStatus;

  // Oprim escaladarea daca:
  // 1. Apelul a fost preluat (dialBridged === 'true')
  // 2. Apelul a fost anulat (dialStatus === 'canceled')
  // 3. Camera (apelantul) a inchis legatura (parentCallStatus === 'completed' sau 'canceled')
  if (
    dialBridged === 'true' ||
    dialStatus === 'canceled' ||
    parentCallStatus === 'completed' ||
    parentCallStatus === 'canceled'
  ) {
    twiml.hangup();
    return callback(null, twiml);
  }

  const rawStep = event.step === undefined ? '0' : String(event.step);
  if (!/^\d+$/.test(rawStep)) {
    twiml.reject({ reason: 'rejected' });
    return callback(null, twiml);
  }
  const step = Number(rawStep);

  const matchLift = fromUri.match(/sip:(lift[1-3])@/);
  if (!matchLift) {
    twiml.reject({ reason: 'rejected' });
    return callback(null, twiml);
  }
  const numeLift = matchLift[1];

  // Protectie anti-flood la initierea apelului (step === 0)
  if (step === 0) {
    const client = context.getTwilioClient();
    let cooldownItem;
    try {
      cooldownItem = await acquirePassengerCooldown(
        client,
        context,
        `pasager-${numeLift}`,
        PASSENGER_COOLDOWN_MS
      );
    } catch (err) {
      return callback(err);
    }
    if (!cooldownItem) {
      twiml.reject({ reason: 'busy' });
      return callback(null, twiml);
    }
  }

  const tehnicieni = [
    context.TEHNICIAN_1,
    context.TEHNICIAN_2
  ].filter(Boolean);

  if (step >= tehnicieni.length) {
    twiml.play(`${baseUrl}/ocupat.mp3`);
    twiml.hangup();
    return callback(null, twiml);
  }

  // FARA twiml.play(apelare.mp3) inainte de Dial!
  // ringTone: 'ro' ofera ton de apel in early media fara a trimite SIP 200 OK prematur.
  // Camera trece in "state":"confirmed" STRICT cand tehnicianul apasa tasta 1!
  const dial = twiml.dial({
    callerId: context.CALLER_ID,
    timeout: 25,
    timeLimit: 180,
    answerOnBridge: true,
    ringTone: 'ro',
    action: `/apel-pasager?step=${step + 1}`
  });

  dial.number({
    url: `/whisper-confirm?lift=${numeLift}&tip=pasager`
  }, tehnicieni[step]);

  return callback(null, twiml);
};






