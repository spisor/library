import { appendFileSync, existsSync, readFileSync, rmSync } from "node:fs";
import { setTimeout as pause } from "node:timers/promises";

interface Stream {
  release(): void;
}

/** The mirror of a `crossing.words` provider in another layer, as weivel/typescript binds contract.h. */
interface Words {
  greet(inputs: { readonly name: string }): Promise<{ readonly text: string }>;
  open(inputs: { readonly token: number; readonly length: number; readonly ends: number }): Promise<Stream>;
  next(inputs: { readonly stream: Stream }): Promise<number | symbol>;
  cancel(inputs: { readonly token: number }): Promise<unknown>;
}

interface Context {
  capability(id: string): unknown;
  readonly capabilities: { all(capability: unknown): Words[] };
}

interface Refused {
  readonly detail?: string;
  readonly fix?: string;
  readonly message: string;
}

const report = process.env.SPISOR_FIXTURE_ACTIVATIONS!;
const requested = `${report}.request`;
const pollMilliseconds = 25;

function say(line: string): void {
  appendFileSync(report, `consumer ${line}\n`);
}

/** Waits for the provider's side of a call, so a release is proven to arrive while the connection lives. */
async function heard(line: string): Promise<void> {
  while (!readFileSync(report, "utf8").includes(`provider ${line}\n`)) await pause(pollMilliseconds, undefined, { ref: false });
}

function found(context: Context): Words[] {
  return context.capabilities.all(context.capability("crossing.words"));
}

async function readsToTheEnd(words: Words): Promise<void> {
  const stream = await words.open({ token: 3, length: 3, ends: 1 });
  const read: number[] = [];
  for (let word = await words.next({ stream }); typeof word === "number"; word = await words.next({ stream })) read.push(word);
  stream.release();
  await heard("released stream 3");
  say(`read ${read.join(" ")} to the end`);
}

async function leavesHalfWay(words: Words): Promise<void> {
  const stream = await words.open({ token: 5, length: 5, ends: 1 });
  say(`read ${String(await words.next({ stream }))} and leaves`);
  stream.release();
  stream.release();
  await heard("released stream 5");
}

async function cancelsAWaitingRead(words: Words): Promise<void> {
  const stream = await words.open({ token: 7, length: 1, ends: 0 });
  await words.next({ stream });
  const waiting = words.next({ stream }).catch(({ detail, fix }: Refused) => say(`waited until ${detail}; ${fix}`));
  await heard("waits on stream 7");
  await words.cancel({ token: 7 });
  await waiting;
  stream.release();
  await heard("released stream 7");
}

async function makesEveryCall(words: Words): Promise<void> {
  say("release_stream" in words ? "is offered a release beside a handle's own" : "is offered no release but a handle's own");
  say(`was told ${(await words.greet({ name: "world" })).text}`);
  await words.greet({ name: "" }).catch(({ detail, fix }: Refused) => say(`was refused: ${detail}; ${fix}`));
  await readsToTheEnd(words);
  await leavesHalfWay(words);
  await cancelsAWaitingRead(words);
  say("is done");
}

async function waitsUntilTheProviderIsLost(words: Words, context: Context): Promise<void> {
  const stream = await words.open({ token: 8, length: 0, ends: 0 });
  await words.next({ stream }).catch((error: Refused) => say(`lost its call: ${error.message}`));
  stream.release();
  while (found(context).length > 0) await pause(pollMilliseconds, undefined, { ref: false });
  say("finds no provider");
}

/** `calls`, `wait`, or a name to greet. */
async function serve(request: string, context: Context): Promise<void> {
  const [words, ...others] = found(context);
  if (words === undefined || others.length > 0) say(`was asked ${request} and finds ${found(context).length} providers`);
  else if (request === "calls") await makesEveryCall(words);
  else if (request === "wait") await waitsUntilTheProviderIsLost(words, context);
  else say(`was told ${(await words.greet({ name: request })).text}`);
}

function takenRequest(): string {
  if (!existsSync(requested)) return "";
  const request = readFileSync(requested, "utf8");
  if (request !== "") rmSync(requested);
  return request;
}

let polling: NodeJS.Timeout | undefined;

export default {
  activate(context: Context): void {
    polling = setInterval(() => {
      const request = takenRequest();
      if (request !== "") serve(request, context).catch((error: unknown) => say(`failed at ${request}: ${String(error)}`));
    }, pollMilliseconds);
    polling.unref();
  },
  deactivate(): void {
    clearInterval(polling);
  },
};
