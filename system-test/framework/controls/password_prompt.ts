// The prompt for a password that a login asks for, an input dialog of the page.
import {byTestId} from "../page.ts";
import type {PageOwner, WaitOptions} from "../page.ts";
import {defaultConnectTimeoutMilliseconds} from "./sessions.ts";

/** The input of the input dialog the frontend names PasswordPrompter. */
const inputSelector = byTestId("input-dialog-input", {dialog: "PasswordPrompter"});

export interface PasswordPromptOptions extends WaitOptions {
    /** A part of what the prompt says the password is for, to wait for that one when a connect asks for several. */
    about?: string;
}

/**
 * Waits for the prompt, types the password into it and confirms it with Enter. The prompt comes during a connect, so
 * it is waited for as long as a connect may take.
 */
export async function answerPasswordPrompt(
    owner: PageOwner,
    password: string,
    {about, timeoutMilliseconds = defaultConnectTimeoutMilliseconds}: PasswordPromptOptions = {},
): Promise<void> {
    // The empty input shows what the password is for.
    const selector = about === undefined ? inputSelector : `${inputSelector}[placeholder*=${JSON.stringify(about)}]`;
    await owner.page.element(selector).click({timeoutMilliseconds});
    await owner.page.insertText(password);
    await owner.page.press("Enter");
    await owner.page.element(`dialog[open] ${selector}`).waitForCount(0, {timeoutMilliseconds});
}
