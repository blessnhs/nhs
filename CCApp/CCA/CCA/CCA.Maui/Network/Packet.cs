using Google.Protobuf;
using System;
using System.Collections.Generic;
using System.Reflection;

namespace CCA
{
    // =====================================================================
    // 클라이언트 패킷 자동 등록 / 전송
    //
    //   수신: Network/PacketHandlers.cs 의 RegisterAll() 안에
    //         On<FOO_RES>(res => { ... });
    //   송신: Packet.Send(new FOO_REQ { VarRoom = 1 });
    //
    // - 패킷 ID 는 메시지의 Id 필드 default 값에서 자동으로 얻는다. (PROTOCOL enum 불필요)
    // - NetProcess.Loop 의 기존 switch 보다 먼저 처리된다. 등록 안 된 ID 는 기존 switch 로 넘어감.
    // - UI 를 건드릴 땐 MainThread.BeginInvokeOnMainThread 로 감싼다. (기존 switch 와 동일)
    // =====================================================================
    public static partial class Packet
    {
        static readonly Dictionary<int, Action<byte[]>> s_handlers = new Dictionary<int, Action<byte[]>>();
        static readonly Dictionary<Type, int> s_ids = new Dictionary<Type, int>();
        static readonly object s_lock = new object();

        static Packet()
        {
            RegisterAll();
        }

        static int IdOf(Type t, IMessage sample)
        {
            lock (s_lock)
            {
                int id;
                if (s_ids.TryGetValue(t, out id))
                    return id;
                PropertyInfo p = t.GetProperty("Id");
                if (p == null)
                    throw new InvalidOperationException(t.Name + " 에 Id 필드가 없습니다 (proto 에 optional PROTOCOL id = 1 [default = ...] 필요)");
                id = Convert.ToInt32(p.GetValue(sample));
                s_ids[t] = id;
                return id;
            }
        }

        /// 수신 핸들러 등록
        public static void On<T>(Action<T> handler) where T : IMessage<T>, new()
        {
            var parser = new MessageParser<T>(() => new T());
            int id = IdOf(typeof(T), new T());
            if (s_handlers.ContainsKey(id))
                System.Diagnostics.Debug.WriteLine("[Packet] duplicate handler " + typeof(T).Name);
            s_handlers[id] = data => handler(parser.ParseFrom(data));
        }

        /// 등록된 핸들러가 있으면 처리하고 true
        public static bool Dispatch(CompletePacket p)
        {
            Action<byte[]> h;
            if (!s_handlers.TryGetValue(p.Protocol, out h))
                return false;
            h(p.Data);
            return true;
        }

        /// 서버로 전송. 연결 안 돼 있으면 false
        public static bool Send<T>(T msg) where T : IMessage<T>
        {
            var c = NetProcess.client;
            if (c == null || c.socket == null || c.socket.Connected == false)
                return false;
            byte[] bytes = msg.ToByteArray();
            return c.WritePacket(IdOf(typeof(T), msg), bytes, bytes.Length);
        }
    }
}
