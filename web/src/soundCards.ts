// The card pick (docs/editor.md#the-card-pick), pure: a settings row whose schema says valuesFrom "soundCards" is drawn
// as a select of the cards soundCards.get lists (docs/control-port.md#sound-cards), each option naming its id and name,
// marked open, used by another node or not settable, an unreachable card disabled with its reason; a free-text option
// for a card not listed; and the list's loader, which asks when the select opens and on Refresh. Which node uses a card
// is worked out from the Graph alone, by the rows each type marks valuesFrom "soundCards": no type is named here.
import type { Graph, SoundCard, SoundCards, TypeSchema } from "./protocol";
import { ConnectionClosedError, RpcError } from "./rpc";

/** The valuesFrom this pick draws. */
export const soundCardsSource = "soundCards";

/**
 * The option that swaps the select for a text field, to type a card that is not listed (one not plugged in yet). Its
 * value can be no card id: ids are letters, digits, _ and -.
 */
export const typeCardOption = " type";

/** One option of the pick. */
export interface CardOption {
  value: string;
  /** "D24Ao — MOTU 24Ao", then its notes after a dash: "open", "used by desk", the reason it is disabled. */
  label: string;
  disabled: boolean;
  /** Each note on its own, as the label joins them. */
  notes: string[];
}

/** Why an unreachable card cannot be picked. */
export const unreachableWords = "not reachable: restart ear's container to open it";

/**
 * The nodes other than `self` that use card `id`: those whose type's schema has a text row marked valuesFrom
 * "soundCards" whose key their settings give as `id` (docs/control-port.md#sound-cards). In the graph's order.
 */
export function cardUsers(
  graph: Graph,
  schemaOf: (type: string) => TypeSchema | undefined,
  id: string,
  self?: string,
): string[] {
  const users: string[] = [];
  for (const node of graph.nodes) {
    if (node.name === self) continue;
    const rows = schemaOf(node.type)?.settings.filter((row) => row.valuesFrom === soundCardsSource) ?? [];
    if (rows.some((row) => node.settings[row.key] === id)) users.push(node.name);
  }
  return users;
}

/** A card's notes: open, used by, and why it is disabled. */
function notesOf(card: SoundCard, users: string[]): { notes: string[]; disabled: boolean } {
  const notes: string[] = [];
  if (card.playback?.open === true || card.capture?.open === true) notes.push("open");
  if (users.length > 0) notes.push(`used by ${users.join(", ")}`);
  const disabled = !card.reachable || card.settable === false;
  if (!card.reachable) notes.push(unreachableWords);
  if (card.settable === false) notes.push("an id the card setting cannot take");
  return { notes, disabled };
}

/**
 * The pick's options over `list`: a placeholder while it is empty and nothing is chosen, the current value first when
 * the list lacks it (kept, "not listed"), each listed card, then the free-text option. `users(id)` names the other nodes
 * that use a card.
 */
export function cardOptions(
  list: SoundCards | undefined,
  current: string,
  users: (id: string) => string[],
): CardOption[] {
  const options: CardOption[] = [];
  const cards = list?.cards ?? [];
  if (current === "") options.push({ value: "", label: "(pick a card)", disabled: true, notes: [] });
  else if (!cards.some((card) => card.id === current)) {
    const notes = [list === undefined ? "not read yet" : "not listed", ...usedBy(users(current))];
    options.push({ value: current, label: labelOf(current, notes), disabled: false, notes });
  }
  for (const card of cards) {
    const { notes, disabled } = notesOf(card, users(card.id));
    options.push({ value: card.id, label: labelOf(`${card.id} — ${card.name}`, notes), disabled, notes });
  }
  options.push({ value: typeCardOption, label: "Type a card id…", disabled: false, notes: [] });
  return options;
}

function usedBy(users: string[]): string[] {
  return users.length > 0 ? [`used by ${users.join(", ")}`] : [];
}

function labelOf(head: string, notes: string[]): string {
  return notes.length > 0 ? `${head} — ${notes.join("; ")}` : head;
}

/** The line under the pick: what the list says as a whole, or why it is not there. */
export function pickWords(state: CardListState): string | undefined {
  if (state.failure !== undefined) return state.failure;
  if (state.list === undefined) return state.asking ? "reading the sound cards…" : undefined;
  if (!state.list.alsa) return "no sound cards: the kernel has no ALSA loaded";
  if (state.list.cards.length === 0) return "no sound cards listed";
  return undefined;
}

/** Why a read failed, in words. */
export function failureWords(error: unknown): string {
  if (error instanceof RpcError && error.data?.code === "sound-cards-timeout")
    return "ear could not read the sound cards within 2 s";
  if (error instanceof ConnectionClosedError) return "the connection closed before the sound cards were read";
  return `the sound cards were not read: ${error instanceof Error ? error.message : String(error)}`;
}

/** The loader's state: the last list read (kept while the next is asked), a read in flight, the last failure. */
export interface CardListState {
  list?: SoundCards;
  asking: boolean;
  failure?: string;
}

/**
 * soundCards.get for one pick: read when the select opens and on Refresh, never cached between, one read at a time
 * (an open while one is in flight waits for it). `changed` hears every new state.
 */
export class CardList {
  private state: CardListState = { asking: false };

  constructor(
    private readonly read: () => Promise<SoundCards>,
    private readonly changed: (state: CardListState) => void,
  ) {}

  get(): CardListState {
    return this.state;
  }

  /** The select opened, or Refresh was pressed. */
  ask(): void {
    if (this.state.asking) return;
    this.set({ ...this.state, asking: true });
    this.read().then(
      (list) => this.set({ list, asking: false }),
      (error: unknown) => {
        const next: CardListState = { asking: false, failure: failureWords(error) };
        if (this.state.list !== undefined) next.list = this.state.list;
        this.set(next);
      },
    );
  }

  private set(state: CardListState): void {
    this.state = state;
    this.changed(state);
  }
}
