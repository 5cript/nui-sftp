// The prompt for a password that a login asks for. It is one dialog of the page with one input.
import type {PageOwner, WaitOptions} from "../page.ts";

const inputSelector = "dialog[open] input";

/** Waits for the prompt, types the password into it and confirms it with Enter. */
export async function answerPasswordPrompt(owner: PageOwner, password: string, options: WaitOptions = {}): Promise<void> {
    const input = owner.page.element(inputSelector);
    await input.click(options);
    await owner.page.insertText(password);
    await owner.page.press("Enter");
    await input.waitForCount(0, options);
}
