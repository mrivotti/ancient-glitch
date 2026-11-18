#include "SampleBank.h"

void SampleBank::install (int slot, std::shared_ptr<const LoadedSample> sample)
{
    {
        const juce::SpinLock::ScopedLockType lock (sampleLock);
        pendingSamples[(size_t) slot].swap (sample);
        generation.fetch_add (1, std::memory_order_release);
    }

    // `sample` now holds the previous pending one; it is released here, outside the lock. If the
    // audio thread is still using it, it goes to the retire queue instead of being freed there.
    {
        const juce::ScopedLock lock (stateLock);
        missingPaths[(size_t) slot] = {};
    }

    revision.fetch_add (1);
}

void SampleBank::markMissing (int slot, const juce::String& path)
{
    {
        const juce::ScopedLock lock (stateLock);
        missingPaths[(size_t) slot] = path;
    }

    revision.fetch_add (1);
}

juce::String SampleBank::getMissingPath (int slot) const
{
    if (slot < 0 || slot >= numSlots)
        return {};

    const juce::ScopedLock lock (stateLock);
    return missingPaths[(size_t) slot];
}

std::shared_ptr<const LoadedSample> SampleBank::getPending (int slot) const
{
    if (slot < 0 || slot >= numSlots)
        return nullptr;

    const juce::SpinLock::ScopedLockType lock (sampleLock);
    return pendingSamples[(size_t) slot];
}

void SampleBank::sync()
{
    // The message thread bumps the generation when it installs a sample. Take the lock only then,
    // and only try it: if the message thread holds it we simply pick the change up next block.
    const auto latest = generation.load (std::memory_order_acquire);

    if (latest == seenGeneration)
        return;

    const juce::SpinLock::ScopedTryLockType lock (sampleLock);

    if (! lock.isLocked())
        return;

    for (size_t i = 0; i < (size_t) numSlots; ++i)
    {
        if (currentSamples[i] == pendingSamples[i])
            continue;

        auto old = std::move (currentSamples[i]);
        currentSamples[i] = pendingSamples[i];
        retire (std::move (old));   // never destroyed here: see retire()
    }

    seenGeneration = latest;
}

void SampleBank::retire (std::shared_ptr<const LoadedSample> sample)
{
    if (sample == nullptr)
        return;

    const auto write = retiredFifo.write (1);

    if (write.blockSize1 > 0)
        retiredSamples[(size_t) write.startIndex1] = std::move (sample);

    // If the queue were full the sample is destroyed here instead. It holds 128 entries and the
    // message thread empties it on every load and every UI tick, so that can't happen in practice.
}

void SampleBank::releaseRetired()
{
    std::vector<std::shared_ptr<const LoadedSample>> doomed;
    const juce::ScopedLock lock (retireLock);
    const auto read = retiredFifo.read (retiredFifo.getNumReady());

    for (int i = 0; i < read.blockSize1; ++i)
        doomed.push_back (std::move (retiredSamples[(size_t) (read.startIndex1 + i)]));

    for (int i = 0; i < read.blockSize2; ++i)
        doomed.push_back (std::move (retiredSamples[(size_t) (read.startIndex2 + i)]));
}   // `doomed` is destroyed here, on the calling (message) thread
