% native.pl の native_h05_alias_chain。user が as の別名で取り込み、別名を持たないモジュールの文脈から既定の取り込みの
% 連鎖で呼ぶ。節 2 は本体に halt があるので、生成コードは rt::interpret_clause でインタプリタの節に入る。
:- module(h05_alias, [ha/1]).

ha(1).
ha(2) :- ( fail -> halt ; true ).
ha(3).
