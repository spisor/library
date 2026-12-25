import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { coreLibraryPath, given, runtimeServiceIds, standardLibraryPath, weivelModule } from "./weivel.mts";

export const runtimeLibraryPath = given("SPISOR_BINDINGS_RUNTIME");
const loaderId = "test-host";

const { Host } = await weivelModule("host");
const { EdgeSource } = await weivelModule("core");
const { loadStandard } = await weivelModule("standard");

export interface Bound {
  readonly [operation: string]: (argument?: object) => Promise<unknown>;
}

export interface Declaration {
  readonly describedBy?: string;
}

export interface Plan {
  readonly mode: number;
  readonly plugins: readonly { readonly directory: string; readonly manifest: string; readonly entry: string }[];
  readonly action_plugin: string | null;
}

export interface Scope {
  readonly config: Bound;
  release(): void;
}

/** runtime loaded on a host given the standard as its reader, a SERVE run of the loader started, its first plugin scoped. */
export interface OpenedRuntime {
  readonly declaration: Declaration;
  readonly runtimeHost: Bound;
  readonly plan: Plan;
  readonly scope: Scope;
  close(): Promise<void>;
}

type Standard = ReturnType<typeof loadStandard>;

function createHost(contractsReader: Standard): any {
  return Host.create({
    edgeSource: EdgeSource.Capabilities,
    coreLibraryPath,
    contractsReader,
    log: { debug() {}, info() {}, warn() {}, error() {} },
  });
}

function readDeclaration(standard: Standard): Declaration {
  const read = standard.readLibrary(readFileSync(join(dirname(runtimeLibraryPath), "library.json"), "utf8"));
  if (read.value === undefined) {
    throw new Error(`the standard refused runtime's declaration: ${read.refusal?.detail}`);
  }
  return read.value as Declaration;
}

/** Loads runtime from its declaration as the host program does, keeping its standard services for the caller. */
export async function openRuntime(): Promise<OpenedRuntime> {
  const standard = loadStandard(standardLibraryPath);
  const host = createHost(standard);
  const declaration = readDeclaration(standard);
  const described = host.loadLibrary(declaration, runtimeLibraryPath, { withheld: [runtimeServiceIds.host, runtimeServiceIds.scope] })
    .described as ReadonlyMap<string, Bound>;
  const runtimeHost = described.get(runtimeServiceIds.host)!;
  const plan = (await runtimeHost.start!({ arguments: ["typescript", loaderId] })) as Plan;
  const scope = (await described.get(runtimeServiceIds.scope)!.open!({ manifest_path: plan.plugins[0]!.manifest })) as Scope;
  return {
    declaration,
    runtimeHost,
    plan,
    scope,
    async close() {
      scope.release();
      await runtimeHost.stop!();
      await host.destroy();
    },
  };
}

/** What runtime's own text says, read through the standard; its descriptions are valid until `release` is called. */
export function readRuntimeContracts(text: string): { named(id: string): { description: object; answeredBy: string | null } | undefined; release(): void } {
  const read = loadStandard(standardLibraryPath).readContracts(Buffer.from(text, "utf8"));
  if (read.value === undefined) {
    throw new Error(`the standard refused runtime's text: ${read.refusal?.detail}`);
  }
  return read.value;
}
