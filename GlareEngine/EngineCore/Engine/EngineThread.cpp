#include "EngineThread.h"

using namespace GlareEngine;

EngineThread& EngineThread::Get()
{
    static EngineThread s_EngineThread;
    return s_EngineThread;
}

EngineThread::EngineThread()
{
    mStopping = false;
    mThreadCountSupport = thread::hardware_concurrency();
    mThreadCount = mThreadCountSupport > 1 ? mThreadCountSupport - 1 : 1; // exclude the main (this) thread
    mThreadNames[this_thread::get_id()] = "Main Thread";

    for (uint32_t i = 0; i < mThreadCount; i++)
    {
        mThreads.emplace_back(thread(&EngineThread::ThreadLoop, this));
        mThreadNames[mThreads.back().get_id()] = "WorkerThread_" + to_string(i);
    }

    EngineLog::AddLog(L"%d threads have been created", mThreadCount);
}

EngineThread::~EngineThread()
{
    Flush(true);

    // Put unique lock on task mutex.
    unique_lock<mutex> lock(mMutexTasks);

    // Set termination flag to true.
    mStopping = true;

    // Unlock the mutex
    lock.unlock();

    // Wake up all threads.
    mConditionVar.notify_all();

    // Join all threads.
    for (auto& thread : mThreads)
    {
        thread.join();
    }

    // Empty worker threads.
    mThreads.clear();
}

uint32_t EngineThread::GetThreadsAvailable() const
{
    std::lock_guard lock(mMutexTasks);
    return mThreadCount - mActiveTasks;
}

void EngineThread::Flush(bool remove_queued)
{
    std::unique_lock lock(mMutexTasks);
    if (remove_queued)
        mTasks.clear();
    mIdle.wait(lock, [this] { return mTasks.empty() && mActiveTasks == 0; });
}

void EngineThread::ThreadLoop()
{
    while (true)
    {
        std::unique_lock lock(mMutexTasks);
        mConditionVar.wait(lock, [this] { return !mTasks.empty() || mStopping; });
        if (mStopping && mTasks.empty())
            return;

        auto task = std::move(mTasks.front());
        mTasks.pop_front();
        ++mActiveTasks;
        lock.unlock();
        task->Execute();
        lock.lock();
        if (--mActiveTasks == 0 && mTasks.empty())
            mIdle.notify_all();
    }
}
