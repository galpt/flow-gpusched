# Contributing to flow-gpusched

Thank you for your interest in this project. The most useful contributions at the moment are reports from other computers, as the patches have only been used with two graphics cards so far.

| Contribution | Accepted |
|---|---|
| Reports of problems | Yes, as a [problem report](https://github.com/galpt/flow-gpusched/issues/new?template=problem-report.yml) |
| Requests to support a driver version, a kernel version, a distribution, or a graphics card | Yes, as a [support request](https://github.com/galpt/flow-gpusched/issues/new?template=support-request.yml) |
| Results from a computer on which flow works | Yes, as a [test result](https://github.com/galpt/flow-gpusched/issues/new?template=test-result.yml) |
| Ideas and questions | Yes, as an [idea or question](https://github.com/galpt/flow-gpusched/issues/new?template=idea.yml) |
| Pull requests | Not from the public at the moment |

## Contents

- [Pull requests](#pull-requests)
- [Reporting a problem](#reporting-a-problem)
- [Requesting support](#requesting-support)
- [Use of large language models](#use-of-large-language-models)
- [Changes by collaborators](#changes-by-collaborators)
- [License of contributions](#license-of-contributions)

## Pull requests

Only collaborators of the repository can open pull requests for now.

The patches change how the kernel uses the graphics card, and a mistake can freeze a computer. Each change therefore has to be tested with every supported version of the driver and of Linux, on every supported distribution, and on real graphics cards, which includes restarts and suspends. The project has one maintainer, who does this next to other work, and cannot give public pull requests the time that they need.

This may change once there is more time for the project. Until then, an idea for a change can be described in an issue. Please ask there before writing a patch, since it may not be possible to review it.

The licenses allow everyone to change the project in a fork, and to share the result under the same terms.

## Reporting a problem

Before opening an issue, please check whether the problem is already described in the [limitations](README.md#limitations), or in an [existing issue](https://github.com/galpt/flow-gpusched/issues?q=is%3Aissue).

The form for [problem reports](https://github.com/galpt/flow-gpusched/issues/new?template=problem-report.yml) asks for everything that is needed to reproduce the problem:

- What happened, what was expected instead, and the steps that lead to it
- When it happened, how often it does, and what changed on the computer before
- The output of `./flow-gpusched.sh status`
- The distribution, the version of the kernel, and the graphics card
- Whether the problem also occurs without flow, which can be [turned off](README.md#turning-flow-off) without removing it
- The messages of the kernel from the time of the problem

The messages of the kernel since the last start are shown by the first command. After a freeze and a restart, the second one shows those from before it.

```sh
sudo journalctl -k -b
sudo journalctl -k -b -1
```

These messages can contain serial numbers and network addresses, which should be removed before they are posted.

If a computer does not start properly with flow, the kernel option `gpu_sched.sched_policy=1` selects the default scheduler for a single start, as described in [Turning flow off](README.md#turning-flow-off).

A security problem should not be reported in a public issue, but by email to <galpt@v.recipes>.

An issue without activity for 30 days is closed automatically. A comment from its author opens it again, so nothing is lost if an answer takes longer.

## Requesting support

The form for [support requests](https://github.com/galpt/flow-gpusched/issues/new?template=support-request.yml) asks for everything that is needed. One issue should be about one version, distribution, or graphics card.

A request is not a promise that the support will be added. Some graphics cards and distributions can only be supported with the help of somebody who has them, and is willing to test.

## Use of large language models

A *large language model* (LLM), such as the one behind a chatbot or a coding assistant, can help to understand a problem. It can also produce reports that look convincing, but describe something that never happened. Reading and disproving such a report takes much longer than creating it.

The following rules apply to issues, comments, and pull requests:

- The author is responsible for everything that they post, and has to understand it. "The LLM said so" is not an explanation.
- A problem has to have occurred on a computer that the author has access to. Outputs, logs, and measurements have to be real, and unchanged except for private data that was removed.
- A mistake that an LLM found in the code has to be confirmed by the author before it is reported, together with a way to reproduce it.
- Text or code that an LLM created has to be marked as such, and does not replace a description in the author's own words.
- Issues, comments, and pull requests may not be posted by automated tools without the approval of the maintainer.

Using an LLM privately, such as to ask questions about the code or to check one's own text, does not have to be mentioned. Translations are welcome, and only need a note that the text was translated. The original text can be added below the translation, in case something was lost in it.

Issues and pull requests that break these rules may be closed without a detailed answer. Accounts that post them repeatedly, in large numbers, or with invented results may be blocked.

The way in which somebody writes is not proof that they used an LLM. Please do not accuse others of it, and [tell the maintainer](CODE_OF_CONDUCT.md#reporting) instead.

These rules follow the idea of the [LLM policy of the Rust project](https://forge.rust-lang.org/policies/llm-usage.html), which describes the reasons in more detail.

## Changes by collaborators

A change should do one thing, and leave everything else as it is. The commit message says what was changed, and why. Each commit is signed, and has a `Signed-off-by` line, with which the author certifies the [Developer Certificate of Origin](https://developercertificate.org):

```sh
git commit -S -s
```

A pull request lists what was tested, with the versions of the driver and of Linux, the distributions, and the graphics cards, and also what was not tested. Depending on the change, the tests are:

| Change | Tests |
|---|---|
| Scripts | `shellcheck -x flow-gpusched.sh`, and installing, updating, and uninstalling on each distribution that is affected |
| GPU scheduler of Linux | The build for each supported series of Linux, the kernel's own tests for the scheduler, and a kernel with KASAN and lockdep in a virtual machine |
| NVIDIA driver | The build for each supported version of the driver, on each distribution that is affected |
| Decisions of flow, in either part | The waits of a light program next to heavy ones on a real graphics card, before and after the change, and a suspend while programs draw |
| README | The same change in all three languages |

## License of contributions

Contributions are accepted under the same licenses as the part that they change, which is described in [COPYRIGHT.md](COPYRIGHT.md). Code from other projects needs a compatible license, and its authors have to be named.

Everyone who takes part in the project is expected to follow the [code of conduct](CODE_OF_CONDUCT.md).
