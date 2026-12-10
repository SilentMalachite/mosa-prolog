% 再開状態の自己末尾呼び出し直前に同名モジュールの翻訳済み同梱ライブラリが再アタッチされたとき、
% 旧単位の while ループを回り続けず新定義（標準 lists:append/3）へ切り替わることを確かめる。
:- use_module(reattach_tail_lists).
:- initialization(main, main).
main :- append([swap], [ok], R), write(R), nl.
