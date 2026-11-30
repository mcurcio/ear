// The card pick (soundCards.ts, docs/editor.md#the-card-pick) built from sound-cards.json's lists and Graph, with the
// real card type's schema from types.json (its card row marked valuesFrom "soundCards"): the options, the nodes using
// a card derived through valuesFrom alone, an unreachable card disabled with its reason, free text kept; the form
// drawing the pick only with the feature and only for that hint; and the loader asking when opened and on Refresh.
import { describe, expect, it } from "vitest";
import { fieldsOf } from "./form";
import type { Graph, RpcErrorResponse, SoundCards, TypeSchema, TypesResult } from "./protocol";
import { soundCardsFeature } from "./protocol";
import { ConnectionClosedError, RpcError } from "./rpc";
import {
  CardList,
  cardOptions,
  cardUsers,
  failureWords,
  pickWords,
  typeCardOption,
  unreachableWords,
  type CardListState,
} from "./soundCards";
import { fixtures, messagesOf } from "./testFixtures";

const messages = messagesOf(fixtures.soundCards.messages);
const answerOf = (id: number) => messages.find((message) => "id" in message && message.id === id)!;
const listed = (answerOf(2) as unknown as { result: SoundCards }).result;
const noAlsa = (answerOf(3) as unknown as { result: SoundCards }).result;
const timeout = (answerOf(7) as RpcErrorResponse).error;

const typesResult = messagesOf(fixtures.types.messages).find(
  (message) => "result" in message && typeof message.result === "object" && message.result !== null && "typeSchemas" in message.result,
) as unknown as { result: TypesResult & { typeSchemas: TypeSchema[] } };
const schemas = new Map(typesResult.result.typeSchemas.map((schema) => [schema.name, schema]));
const schemaOf = (type: string) => schemas.get(type);
const cardSchema = schemaOf("card")!;

/** sound-cards.json's graph (desk on D24Ao), with a second card node, hall, the one whose pick is drawn. */
function graphWithHall(card: string): Graph {
  const graph = structuredClone(fixtures.soundCards.graph);
  const desk = graph.nodes.find((node) => node.name === "desk")!;
  graph.nodes.push({ ...structuredClone(desk), name: "hall", settings: { card, playback: 2 } });
  return graph;
}

describe("the card pick's options", () => {
  it("the card row's schema says valuesFrom soundCards, and the fixture lists its shapes", () => {
    expect(cardSchema.settings.find((row) => row.key === "card")?.valuesFrom).toBe("soundCards");
    expect(listed.alsa).toBe(true);
    expect(listed.cards.map((card) => card.id)).toEqual(["PCH", "D24Ao", "Out", "my.card"]);
  });

  it("names each card by id and name, marks it open, used by another node, or disabled with its reason", () => {
    const graph = graphWithHall("PCH");
    const users = (id: string) => cardUsers(graph, schemaOf, id, "hall");
    const options = cardOptions(listed, "PCH", users);
    expect(options.map((option) => option.value)).toEqual(["PCH", "D24Ao", "Out", "my.card", typeCardOption]);
    const [pch, motu, out, odd, typed] = options;
    expect(pch).toEqual({ value: "PCH", label: "PCH — HDA Intel PCH — open", disabled: false, notes: ["open"] });
    expect(motu!.label).toBe(`D24Ao — MOTU 24Ao — used by desk; ${unreachableWords}`);
    expect(motu!.disabled).toBe(true);
    expect(out).toEqual({ value: "Out", label: "Out — USB Out", disabled: false, notes: [] });
    expect(odd!.disabled).toBe(true);
    expect(odd!.notes).toEqual([unreachableWords, "an id the card setting cannot take"]);
    expect(typed).toEqual({ value: typeCardOption, label: "Type a card id…", disabled: false, notes: [] });
  });

  it("keeps a value the list lacks first, so a card not plugged in yet stays the node's", () => {
    const graph = graphWithHall("Later");
    const options = cardOptions(listed, "Later", (id) => cardUsers(graph, schemaOf, id, "hall"));
    expect(options[0]).toEqual({ value: "Later", label: "Later — not listed", disabled: false, notes: ["not listed"] });
    expect(cardOptions(undefined, "Later", () => [])[0]!.label).toBe("Later — not read yet");
  });

  it("offers a placeholder while nothing is chosen, and only free text when ear has no ALSA", () => {
    const options = cardOptions(noAlsa, "", () => []);
    expect(options.map((option) => option.value)).toEqual(["", typeCardOption]);
    expect(options[0]!.disabled).toBe(true);
  });

  it("derives a card's users from the Graph through valuesFrom alone, never the node itself", () => {
    const graph = graphWithHall("D24Ao");
    expect(cardUsers(graph, schemaOf, "D24Ao", "hall")).toEqual(["desk"]);
    expect(cardUsers(graph, schemaOf, "D24Ao")).toEqual(["desk", "hall"]);
    // A type whose row of the same key carries no valuesFrom uses no card.
    const plain: TypeSchema = { ...cardSchema, settings: cardSchema.settings.map(({ valuesFrom: _, ...row }) => row) };
    expect(cardUsers(graph, (type) => (type === "card" ? plain : undefined), "D24Ao")).toEqual([]);
    // Without the schemas held, nothing is said.
    expect(cardUsers(graph, () => undefined, "D24Ao")).toEqual([]);
  });
});

describe("the form", () => {
  const desk = fixtures.soundCards.graph.nodes.find((node) => node.name === "desk")!;

  it("draws the card row as the pick only with the feature", () => {
    expect(fixtures.soundCards.graph.features).toContain(soundCardsFeature);
    const field = (soundCards: boolean) =>
      fieldsOf(cardSchema, desk.settings, new Map(), undefined, { soundCards }).find((one) => one.key === "card")!;
    expect(field(true).soundCards).toBe(true);
    expect(field(true).control).toBe("text");
    expect(field(true).value).toBe("D24Ao");
    expect(field(false).soundCards).toBeUndefined();
  });

  it("draws a valuesFrom it does not know as plain text", () => {
    const schema: TypeSchema = {
      ...cardSchema,
      settings: cardSchema.settings.map((row) => (row.key === "card" ? { ...row, valuesFrom: "midiPorts" } : row)),
    };
    const field = fieldsOf(schema, desk.settings, new Map(), undefined, { soundCards: true }).find(
      (one) => one.key === "card",
    )!;
    expect(field.soundCards).toBeUndefined();
    expect(field.control).toBe("text");
  });
});

describe("the list's loader", () => {
  function loader(answers: Array<SoundCards | Error>) {
    const states: CardListState[] = [];
    const pending: Array<() => void> = [];
    let reads = 0;
    const list = new CardList(
      () =>
        new Promise<SoundCards>((resolve, reject) => {
          ++reads;
          const answer = answers.shift()!;
          pending.push(() => (answer instanceof Error ? reject(answer) : resolve(answer)));
        }),
      (state) => states.push(state),
    );
    return { list, states, pending, reads: () => reads };
  }
  const settle = async (pending: Array<() => void>) => {
    pending.shift()!();
    await Promise.resolve();
    await Promise.resolve();
  };

  it("asks when the select opens, once while a read is in flight, and afresh on Refresh", async () => {
    const { list, pending, reads } = loader([listed, noAlsa]);
    expect(pickWords(list.get())).toBeUndefined();
    list.ask(); // the select opened
    list.ask(); // pressed again while it reads
    expect(reads()).toBe(1);
    expect(pickWords(list.get())).toBe("reading the sound cards…");
    await settle(pending);
    expect(list.get()).toEqual({ list: listed, asking: false });
    list.ask(); // Refresh: never cached
    expect(reads()).toBe(2);
    expect(list.get().list).toBe(listed); // the last list stays drawn while the next is read
    await settle(pending);
    expect(pickWords(list.get())).toBe("no sound cards: the kernel has no ALSA loaded");
  });

  it("says why a read failed and keeps the last list", async () => {
    const { list, pending } = loader([listed, new RpcError(timeout)]);
    list.ask();
    await settle(pending);
    list.ask();
    await settle(pending);
    expect(list.get().list).toBe(listed);
    expect(pickWords(list.get())).toBe("ear could not read the sound cards within 2 s");
    expect(failureWords(new ConnectionClosedError())).toBe("the connection closed before the sound cards were read");
  });
});
