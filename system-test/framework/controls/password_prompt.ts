// The prompt for a password that a login asks for, an input dialog of the page.
import {byTestId} from "../page.ts";
import type {PageOwner, WaitOptions} from "../page.ts";
import {defaultConnectTimeoutMilliseconds} from "./sessions.ts";

/** The input of the input dialog the frontend names PasswordPrompter. */
const inputSelector = byTestId("input-dialog-input", {dialog: "PasswordPrompter"});

/**
 * Waits for the prompt, types the password into it and confirms it with Enter. The prompt comes during a connect, so
 * it is waited for as long as a connect may take.
 */
export async function answerPasswordPrompt(
    owner: PageOwner,
    password: string,
    {timeoutMilliseconds = defaultConnectTimeoutMilliseconds}: WaitOptions = {},
): Promise<void> {
    await owner.page.element(inputSelector).click({timeoutMilliseconds});
    await owner.page.insertText(password);
    await owner.page.press("Enter");
    await owner.page.element(`dialog[open] ${inputSelector}`).waitForCount(0, {timeoutMilliseconds});
}
