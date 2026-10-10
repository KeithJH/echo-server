import { check } from 'k6'
import { Socket } from 'k6/x/tcp';

export const options = {
  discardResponseBodies: true,
  scenarios: {
    default: {
      executor: 'ramping-vus',
      stages: [
        { duration: '10s', target: 10 },
        { duration: '10s', target: 10 },
        { duration: '10s', target: 0 },
      ],
    }
  }
};

const payload = `
A somewhat long string to pad out the payload
A somewhat long string to pad out the payload
A somewhat long string to pad out the payload
A somewhat long string to pad out the payload
A somewhat long string to pad out the payload
A somewhat long string to pad out the payload
    `;
const payloadLength = payload.length;

export default async function () {
  const socket = new Socket();

  const closed = new Promise((resolve) => {
    socket.on('close', () => {
      //console.log('Connection closed');
      resolve();
    });
  });

  socket.on('error', (err) => {
    console.error('Error:', err);
    socket.destroy();
  });

  let readSize = 0;
  socket.on('data', (data) => {
    readSize += data.length;
    //console.log('Received:', new TextDecoder().decode(data));

    if (readSize == payloadLength)
      socket.destroy();
  });

  const host = __ENV.TCP_HOST || 'localhost';
  const port = __ENV.TCP_PORT || '8080';

  await socket.connect(port, host);
  await socket.write(payload);

  await closed;
  check(readSize, { 'Verify data length': (readSize) => readSize == payloadLength });
}
