# Cancel behavior

What a cancel in the operation queue does with the partial file of a transfer and with its card.

| Code | Partial file | Card |
|---|---|---|
| KS | kept | stays in the queue, can continue |
| KR | kept | removed from the queue |
| ES | deleted | stays in the queue |
| ER | deleted | removed from the queue |

No setting changes what a cancel does, the choice is made per cancel. The menu next to Cancel All shows once a
transfer that can keep its partial file was queued.

An archive transfer never keeps its partial archive, nothing continues it. Every cancel of one gives ES.

A copy or move, on this computer or within the server, is never continued either, so every cancel of one gives ES. What
was complete before the cancel stays at its destination. A cancelled move removes no original that was only copied so
far, that item is at both places then.

A delete that waits to remove the source of the cancelled operation keeps waiting. Cancel it and ask for it again. A
delete that waits to remove the destination goes on.

A transfer that fails is no cancel: a failed upload keeps its partial file, a failed download deletes it unless
"Delete Partial Files on Failure" is off in the download options.

## Single operation

| Action | Result |
|---|---|
| Cancel button | ES |
| Cancel and delete partial files | ES |
| Cancel and keep partial files | KS |
| Trashcan on an ES card | ER |
| Trashcan on a KS card | ER |
| Menu next to that trashcan, "Remove and keep the partial files" | KR |

## Cancel All

| Action | Running or queued | Already cancelled, file deleted | Already cancelled, file kept |
|---|---|---|---|
| Cancel All | ES | ER | KR |
| Cancel all and delete partial files | ES | ER | ER |
| Cancel all and keep partial files | KS | ER | KR |

Finished and failed cards are removed by all three, like the cancelled ones. A failed one stays listed in the Failed
tab. The operations a Cancel All cancels stay as cancelled cards, a second Cancel All removes them.

A card whose kept partial file is deleted (ER from KS) goes once the file is gone. When the file cannot be deleted
the card stays, to try again.

A partial file that another transfer uses is not deleted, it belongs to that one: the same upload started again
continues or replaces it. The same holds while another card keeps it. The card that was to delete it goes.

Discarding or removing a card right after Continue cancels the transfer that goes on.

## What the card says

An ES card of a download says that the partial files were deleted, they are local. That of an upload only says that it
was cancelled: the server may be out of reach already, and then the file stays there.

That of a copy or move of several items says how many of them arrived, also the ones the server finished after the
cancel. The percentage is where the cancel stopped it. Items that failed before the cancel are behind "Error!" on the
card, which is in the Failed tab then too.

## While the connection is lost

A running or queued operation waits for the next connection, its card says so. Copies and moves within the server,
archive transfers and deletes are different, see below. Cancelling an operation gives the same results as above.

A partial file on the server cannot be deleted before a session is connected: the card stays, says that it is deleted
on the next connection, and goes once that happened. The same holds for a card that kept its partial file and is
removed with it. Nothing takes such a card away before, a Cancel All neither. When the next connection cannot delete
the file either, the card stays: its trashcan tries again, and so does every connection after that.

A cancel that the connection did not live to confirm is carried out like one after the loss.

A copy or move within the server, and an archive transfer, cannot go on after a loss, also when it was still queued. Its
card says so and counts as failed after the reconnect. The unfinished files of the copy are deleted on the next
connection.

A delete on the server does not go on by itself. After the reconnect its card asks for Continue or Cancel.

Any other operation the next connection cannot go on with stays too. Its card says why and offers Continue
and Cancel, and the connection after that tries again.

Continue is not available until a session is connected.

With "Auto Remove Completed operations" on, a card without kept partial files (ES) goes by itself 5 seconds after it
ended. A card that kept its partial file (KS) stays until it is continued or removed.

A partial file that was kept without its card (KR) is continued by starting the same transfer again with "Try to
Continue" on.
