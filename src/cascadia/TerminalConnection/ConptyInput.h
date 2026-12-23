// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

namespace winrt::Microsoft::Terminal::TerminalConnection::implementation
{
    // Ordered protocol input for application-only connections. The submitter
    // can be the output reader: it must never wait for pipe capacity. One work
    // item owns the in-flight buffer; the connection owns the pipe until Join.
    class ConptyInput final
    {
    public:
        static constexpr size_t MaxBytes = 256 * 1024;

        explicit ConptyInput(HANDLE pipe, DWORD writeTimeout = 5000) :
            _pipe{ pipe }, _writeTimeout{ writeTimeout }
        {
            _stop.create(wil::EventOptions::ManualReset);
            _completed.create(wil::EventOptions::ManualReset);
            _work.reset(CreateThreadpoolWork(_run, this, nullptr));
            THROW_LAST_ERROR_IF_NULL(_work);
        }

        ~ConptyInput()
        {
            Retire();
            // _work is destroyed first and waits for a running callback.
        }

        HANDLE StopEvent() const noexcept
        {
            return _stop.get();
        }

        // Admission is not a receipt from the application. Charge both the
        // queued and in-flight bytes, and never split or discard a reply to fit.
        HRESULT Submit(std::wstring_view data) noexcept
        {
            const auto guard = _lock.lock_exclusive();
            if (_retired)
            {
                return FAILED(_result) ? _result : RO_E_CLOSED;
            }
            if (data.empty())
            {
                return S_OK;
            }
            try
            {
                const auto available = MaxBytes - _outstanding;
                if (data.size() > available)
                {
                    return _fail(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
                }
                std::string bytes;
                if (const auto hr = til::u16u8(data, bytes); FAILED(hr))
                {
                    return _fail(hr);
                }
                if (bytes.size() > available)
                {
                    return _fail(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
                }
                _pending.append(bytes);
                const auto idle = _outstanding == 0;
                _outstanding += bytes.size();
                if (idle)
                {
                    SubmitThreadpoolWork(_work.get());
                }
                return S_OK;
            }
            catch (...)
            {
                return _fail(wil::ResultFromCaughtException());
            }
        }

        void Retire() noexcept
        {
            const auto guard = _lock.lock_exclusive();
            if (!_retired)
            {
                if (!_pending.empty())
                {
                    _result = HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED);
                }
                _retired = true;
                _stop.SetEvent();
            }
        }

        [[nodiscard]] HRESULT Join() noexcept
        {
            Retire();
            // Retire already accounted for unissued work. Only a running
            // operation owns storage that must survive until completion.
            WaitForThreadpoolWorkCallbacks(_work.get(), TRUE);
            const auto guard = _lock.lock_exclusive();
            std::string{}.swap(_pending);
            _outstanding = 0;
            return _result;
        }

    private:
        // Called only with _lock held. Wake a pending reader on writer failure.
        HRESULT _fail(HRESULT hr) noexcept
        {
            if (SUCCEEDED(_result))
            {
                _result = hr;
            }
            _retired = true;
            _stop.SetEvent();
            return _result;
        }

        static void CALLBACK _run(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) noexcept
        {
            static_cast<ConptyInput*>(context)->_drain();
        }

        void _drain() noexcept
        {
            std::string batch;
            for (;;)
            {
                {
                    const auto guard = _lock.lock_exclusive();
                    if (_retired)
                    {
                        return;
                    }
                    batch.swap(_pending);
                }
                const auto hr = _write(batch);
                const auto guard = _lock.lock_exclusive();
                if (FAILED(hr))
                {
                    _fail(hr);
                    return;
                }
                _outstanding -= batch.size();
                if (_pending.empty() || _retired)
                {
                    return;
                }
                batch.clear();
            }
        }

        HRESULT _write(std::string_view bytes) noexcept
        {
            OVERLAPPED operation{ .hEvent = _completed.get() };
            DWORD written{};
            if (!WriteFile(_pipe, bytes.data(), gsl::narrow_cast<DWORD>(bytes.size()), &written, &operation))
            {
                const auto error = GetLastError();
                if (error != ERROR_IO_PENDING)
                {
                    return HRESULT_FROM_WIN32(error);
                }
                const HANDLE events[]{ _completed.get(), _stop.get() };
                const auto wait = WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, _writeTimeout);
                if (wait != WAIT_OBJECT_0)
                {
                    const auto reason = wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : (wait == WAIT_FAILED ? GetLastError() : ERROR_OPERATION_ABORTED);
                    CancelIoEx(_pipe, &operation);
                    // Cancellation is a request, not proof that the kernel has
                    // finished using the OVERLAPPED or the batch storage.
                    GetOverlappedResult(_pipe, &operation, &written, TRUE);
                    return HRESULT_FROM_WIN32(reason);
                }
                if (!GetOverlappedResult(_pipe, &operation, &written, TRUE))
                {
                    return HRESULT_FROM_WIN32(GetLastError());
                }
            }
            return written == bytes.size() ? S_OK : HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        }

        HANDLE _pipe;
        DWORD _writeTimeout;
        wil::srwlock _lock;
        wil::unique_event _stop;
        wil::unique_event _completed;
        std::string _pending;
        size_t _outstanding = 0;
        HRESULT _result = S_OK;
        bool _retired = false;
        wil::unique_threadpool_work _work;
    };
}
