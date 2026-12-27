// WEB DEMO's page. It runs in a locked frame: no network, and it can only talk to its own app through `radio`.
declare const radio: {
  send(text: string): Promise<string[]>;           // to the app on the radio; its answer lines
  onMessage(fn: (text: string) => void): void;     // what the app says on its own (MON_Event "msg")
};

const input = document.getElementById('text') as HTMLInputElement;
const log = document.getElementById('log') as HTMLUListElement;

function add(line: string): void {
  const item = document.createElement('li');
  item.textContent = line;
  log.prepend(item);
}

document.getElementById('say')!.addEventListener('submit', async (e: Event) => {
  e.preventDefault();
  const text: string = input.value.trim();
  if (!text) return;
  try {
    const answer = await radio.send(text);
    add(`Sent "${text}": ${answer.join(' ')}`);
    input.value = '';
  } catch (err) {
    add(`Not sent: ${(err as Error).message}`);
  }
});

radio.onMessage(text => add(text));
