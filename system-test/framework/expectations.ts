// Checks that hold what a test is about and leave out order and wording.
import assert from "node:assert/strict";

/** Matches the part as a whole word: "CR" is not in "CRLF", "1" not in "12". */
export function mentionPattern(part: string): RegExp {
    return new RegExp(`(?<!\\w)${part.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")}(?!\\w)`);
}

/** Asserts that the text mentions every part, wherever it says so. */
export function assertMentions(text: string, ...parts: string[]): void {
    for (const part of parts)
        assert.match(text, mentionPattern(part), `"${text}" mentions "${part}"`);
}

/** Asserts that the text mentions none of the parts. */
export function assertMentionsNone(text: string, ...parts: string[]): void {
    for (const part of parts)
        assert.doesNotMatch(text, mentionPattern(part), `"${text}" does not mention "${part}"`);
}

/** Asserts that the lists hold the same items as often, in any order. */
export function assertSameItems<Item>(actual: Item[], expected: Item[]): void {
    const sorted = (items: Item[]) => items.map((item) => JSON.stringify(item)).sort();
    assert.deepEqual(sorted(actual), sorted(expected));
}

/** Asserts that the list holds every one of the items, whatever else it holds. */
export function assertLists(actual: Array<string | null>, items: string[]): void {
    const missing = items.filter((item) => !actual.includes(item));
    assert.deepEqual(missing, [], `missing in ${actual.join(", ")}`);
}
